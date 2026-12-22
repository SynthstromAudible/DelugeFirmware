/// @file
/// @brief The instrument clip scene's kit rows: the drag, the drum flip, the drum creator, and the rows' scroll.
///
/// | Held | Input | Arm |
/// |---|---|---|
/// | the selected kit row's audition alone | its mute pad | the drag, until the mute pad's release |
/// | the drag | vertical turn | `ClipEdits::move_kit_row`: the row a place up or down, the rows with it |
/// | nothing, notes or auditions | vertical turn | `NoteRowEdits::scroll_rows` |
/// | nothing | audition pad down on a kit's pad row with no drum | the drum creator opens, "NONE" shown |
/// | the creator, SELECT | select turn | the next unused drum chosen and shown |
/// | the creator | its pad's release | the chosen drum's row made |
/// | the creator | MIDI, CV or SYNTH | a new drum of that type for the row, auditioned |
/// | the creator | LOAD or KIT; RECORD | the sample browser; the recorder, on a new sound drum for the row |
/// | the creator | BACK | the creator closed |
/// | kit auditions only, SELECT | select turn | the selected row's drum flipped |
/// | kit auditions only | MIDI, CV or SYNTH | the selected row's drum replaced by a new one of that type |
/// | kit auditions only | LOAD or KIT; RECORD | the sample browser; the recorder, on the selected row |
///
/// Any audition press or release ends the drag.

#include "project/clip_address.h"
#include "project/features.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/drum_creator.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "project/drum_type.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/song_actions.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/instrument_clip/instrument_clip_state.h"
#include "ui/scenes/services/auditions.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_code_notice.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::UiContext;

namespace {

/// @return The drum type an instrument button makes; none for another button.
[[nodiscard]] std::optional<project::DrumType> drum_type_of(ButtonId button) {
	switch (button) {
	case ButtonId::Midi:
		return project::DrumType::MIDI;
	case ButtonId::Cv:
		return project::DrumType::GATE;
	case ButtonId::Synth:
		return project::DrumType::SOUND;
	default:
		return std::nullopt;
	}
}

} // namespace

void InstrumentClipScene::set_creator(std::optional<NewKitRow> creator) {
	const bool was_open = state_.new_kit_row.has_value();
	state_.new_kit_row = creator;
	if (was_open != creator.has_value() && ports_ != nullptr && ports_->drum_creator != nullptr) {
		ports_->drum_creator->hold_mode(bind::KitRowMode::AddingRow, creator.has_value());
	}
}

void InstrumentClipScene::set_dragging(bool dragging) {
	if (std::exchange(state_.dragging_kit_row, dragging) != dragging && ports_ != nullptr
	    && ports_->drum_creator != nullptr) {
		ports_->drum_creator->hold_mode(bind::KitRowMode::DraggingRow, dragging);
	}
}

bool InstrumentClipScene::kit_pad_row_without_drum(uint8_t y) const {
	if (!clip_.has_value() || ports_->clip_rows == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	if (!screen.has_value() || !screen->kit) {
		return false;
	}
	const auto rows = ports_->clip_rows->rows_on_screen(clip, screen->y_scroll);
	const std::optional<bind::RowFact>& fact = rows[y];
	const auto* named = fact.has_value() ? std::get_if<project::NoteRowAddress>(&fact->row) : nullptr;
	return named == nullptr || !ports_->clip_rows->drum_name(*named).has_value();
}

bool InstrumentClipScene::kit_row_drag_pad(uint8_t y, bool on, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	if (!clip_.has_value() || ports_->clip_rows == nullptr || s == nullptr) {
		return false;
	}
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(*clip_);
	const std::optional<services::SelectedRow> selected = s->selected_row();
	if (!screen.has_value() || !screen->kit || !selected.has_value() || selected->y != y || !s->auditioning()
	    || s->auditioned_rows().count() != 1) {
		return false;
	}
	if (on) {
		if (!auditioning_only(ctx) || ctx.held.has(ButtonId::XEnc)) {
			return false;
		}
		set_dragging(true);
		return true;
	}
	const bool was = state_.dragging_kit_row;
	set_dragging(false);
	return was;
}

bool InstrumentClipScene::creator_pad(uint8_t y, bool on, const UiContext& ctx) {
	if (!clip_.has_value() || !kit_pad_row_without_drum(y)) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const services::NoteEditSession* s = session();
	if (on) {
		if (ports_->note_holds != nullptr) {
			ports_->note_holds->press_without_row(clip);
		}
		// Only with nothing else going on: no audition, no notes, no button mode, no screen over the view, no record
		// count-in
		const bool idle = s != nullptr && !bind::engine_mode_active(ports_) && !s->auditioning() && s->count() == 0
		                  && !state_.new_kit_row && !state_.x_mode && !state_.session_held
		                  && !ctx.held.has(ButtonId::Load) && !ctx.held.has(ButtonId::Save)
		                  && ports_->drum_creator != nullptr && ports_->drum_creator->may_open();
		const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
		if (idle && screen.has_value()) {
			// No further than one row past either end of the rows
			const int32_t lowest = -1 - screen->y_scroll;
			const int32_t highest = screen->kit_rows - screen->y_scroll;
			set_creator(NewKitRow{.y = static_cast<int16_t>(std::min<int32_t>(std::max<int32_t>(y, lowest), highest)),
			                      .drum = std::nullopt,
			                      .quiet = ctx.held.has(ButtonId::Shift)});
			if (services::NoteEditSession* named = session(); named != nullptr) {
				services::show_drum(*named, ports_->drum_creator->drum(clip, std::nullopt));
			}
		}
		return true;
	}
	// Legacy ends the creator on a release only in its mode alone: under X's mode it stays open
	if (state_.new_kit_row.has_value() && !state_.x_mode) {
		const NewKitRow made = *state_.new_kit_row;
		set_creator(std::nullopt);
		if (ports_->drum_creator != nullptr) {
			ports_->drum_creator->release(clip, made.y, made.drum);
		}
		// The name its press showed goes with the release.
		if (s != nullptr && s->readout().up()) {
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
	}
	return true;
}

bool InstrumentClipScene::audition_save(bool on, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	// Legacy's "auditioning" mode exactly, the SAVE press itself the only hold besides the audition (a record count-in
	// beside it fails the test)
	if (s == nullptr || !clip_.has_value() || bind::engine_mode_active(ports_) || !s->auditioning() || s->count() != 0
	    || state_.session_held || state_.x_mode || ctx.held.has(ButtonId::Load) || quantize_.running()
	    || ports_->clip_rows == nullptr || ports_->clip_commands == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	// Only a kit's sound drum has a row to save; every other press, and the release, is taken and does nothing.
	if (!on || !screen.has_value() || !screen->kit) {
		return true;
	}
	const std::optional<project::RowAddress> row = auditioned_row();
	const auto* named = row ? std::get_if<project::NoteRowAddress>(&*row) : nullptr;
	if (named == nullptr) {
		return true;
	}
	if (ports_->audition_voices != nullptr) {
		services::Auditions{*session(), *ports_->audition_voices}.cancel_all(clip);
	}
	base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	(void)ports_->clip_commands->save_kit_row(*named);
	return true;
}

bool InstrumentClipScene::stem_export_button(ButtonId button, bool on) {
	if (ports_ == nullptr) {
		return false;
	}
	if (button == ButtonId::Back && ports_->audio != nullptr
	    && ports_->audio->stem_export().value_or(bind::StemExportProgress{.running = false}).running) {
		if (on && ports_->root_views != nullptr) {
			ports_->root_views->open_stem_export_cancel();
		}
		return true;
	}
	if (button != ButtonId::Record || controls_ == nullptr || !controls_->holding_save()) {
		return false;
	}
	const std::optional<bind::ClipScreenFacts> screen =
	    on && clip_.has_value() && ports_->clip_rows != nullptr ? ports_->clip_rows->screen(*clip_) : std::nullopt;
	if (!screen || !screen->kit) {
		return true;
	}
	// Refused too while an export is in flight, a cancelled one's teardown included: one export at a time.
	const bool exporting = ports_->audio != nullptr && ports_->audio->stem_export().has_value();
	if (const bind::Transport* transport = ports_->transport;
	    exporting
	    || (transport != nullptr
	        && (transport->clocks_active() || transport->recording() != bind::TransportRecording::OFF
	            || transport->arrangement_mode()))) {
		base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
	}
	else if (ports_->song_actions != nullptr) {
		ports_->song_actions->start_drum_stem_export();
		// The export took the SAVE hold: its release opens no save browser.
		controls_->end_save_hold();
	}
	return true;
}

bool InstrumentClipScene::kit_row_button(ButtonId button, bool on, const UiContext& ctx) {
	if (button == ButtonId::Save && kit_row_delete(on, ctx)) {
		return true;
	}
	if (button == ButtonId::Save && audition_save(on, ctx)) {
		return true;
	}
	// SELECT over more than one audition: the note-row editor edits one row only
	if (button == ButtonId::SelectEnc && on && auditioning_only(ctx) && !state_.x_mode
	    && session()->auditioned_rows().count() != 1) {
		base::notify::notice_text("Please select only one row");
		return true;
	}
	bind::DrumCreator* creator = ports_ != nullptr ? ports_->drum_creator : nullptr;
	if (creator == nullptr || !clip_.has_value()) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	if (state_.new_kit_row.has_value()) {
		return creator_button(*creator, clip, *state_.new_kit_row, button, on, ctx);
	}
	return audition_kit_button(*creator, clip, button, on, ctx);
}

bool InstrumentClipScene::creator_button(bind::DrumCreator& creator, project::ClipAddress clip, NewKitRow made,
                                         ButtonId button, bool on, const UiContext& ctx) {
	switch (button) {
	case ButtonId::Back:
		if (on) {
			set_creator(std::nullopt);
		}
		return true;
	case ButtonId::Load:
	case ButtonId::Kit:
		if (on) {
			set_creator(std::nullopt);
			services::show_error(creator.open(clip, made.y, /*record=*/false, made.quiet));
		}
		return true;
	case ButtonId::Record: {
		if (!on) {
			return false;
		}
		// An error closes the creator, as an opened guest does.
		const std::expected<bool, bind::ErrorCode> opened = creator.open(clip, made.y, /*record=*/true, made.quiet);
		if (!opened.value_or(true)) {
			return false;
		}
		services::show_error(opened);
		set_creator(std::nullopt);
		return true;
	}
	default:
		break;
	}
	const std::optional<project::DrumType> type = drum_type_of(button);
	if (!type.has_value() || ctx.held.has(ButtonId::Save) || ctx.held.has(ButtonId::Load)) {
		return false;
	}
	if (on) {
		const std::expected<bind::DrumMade, bind::ErrorCode> drum = creator.create_drum(clip, made.y, *type);
		services::show_error(drum);
		if (services::NoteEditSession* named = session(); named != nullptr && drum.has_value() && drum->shown) {
			services::show_drum(*named, *drum->shown);
		}
		if (!drum.has_value() || drum->closes) {
			set_creator(std::nullopt);
		}
	}
	return true;
}

bool InstrumentClipScene::audition_kit_button(bind::DrumCreator& creator, project::ClipAddress clip, ButtonId button,
                                              bool on, const UiContext& ctx) {
	// Legacy's "auditioning" mode exactly: a row auditioned and nothing else going on but this press
	if (!auditioning_only(ctx, button) || state_.x_mode) {
		return false;
	}
	const std::optional<bind::ClipScreenFacts> screen =
	    ports_->clip_rows != nullptr ? ports_->clip_rows->screen(clip) : std::nullopt;
	const bool kit = screen.has_value() && screen->kit;
	switch (button) {
	case ButtonId::Record: {
		if (!on || !kit) {
			return false;
		}
		const std::expected<bool, bind::ErrorCode> opened = creator.open_on_audition(clip, /*record=*/true);
		if (!opened.value_or(true)) {
			return false;
		}
		services::show_error(opened);
		return true;
	}
	case ButtonId::Load:
	case ButtonId::Kit:
		// A kit's row opens the drum creator on it, a synth its first oscillator's file selector; any clip takes them
		if (on) {
			services::show_error(creator.open_on_audition(clip, /*record=*/false));
		}
		return true;
	default:
		break;
	}
	const std::optional<project::DrumType> type = drum_type_of(button);
	if (!type.has_value()) {
		return false;
	}
	if (on && kit) {
		const std::expected<std::optional<bind::DrumShown>, bind::ErrorCode> drum = creator.replace_drum(clip, *type);
		services::show_error(drum);
		if (services::NoteEditSession* named = session(); named != nullptr && drum.has_value() && drum->has_value()) {
			services::show_drum(*named, **drum);
		}
	}
	return true;
}

bool InstrumentClipScene::kit_row_select(int8_t offset, const UiContext& ctx) {
	bind::DrumCreator* creator = ports_ != nullptr ? ports_->drum_creator : nullptr;
	if (creator == nullptr || !clip_.has_value()) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	if (state_.new_kit_row.has_value()) {
		if (ctx.held.has(ButtonId::SelectEnc)) {
			NewKitRow& made = *state_.new_kit_row;
			made.drum = creator->next_unused_drum(clip, made.drum, offset);
			if (services::NoteEditSession* named = session(); named != nullptr) {
				services::show_drum(*named, creator->drum(clip, made.drum));
			}
		}
		return true;
	}
	const std::optional<bind::ClipScreenFacts> screen =
	    ports_->clip_rows != nullptr ? ports_->clip_rows->screen(clip) : std::nullopt;
	if (!screen.has_value() || !screen->kit || !ctx.held.has(ButtonId::SelectEnc) || !auditioning_only(ctx)
	    || state_.x_mode) {
		return false;
	}
	// The row's new drum named, as an audition names its row's
	const std::expected<std::optional<uint8_t>, bind::ErrorCode> flipped = creator->flip_auditioned(clip, offset);
	services::show_error(flipped);
	if (const std::optional<uint8_t> y = flipped.value_or(std::nullopt);
	    y.has_value() && ports_->audition_voices != nullptr && session() != nullptr) {
		services::show_shown(*session(), ports_->audition_voices->shown(clip, *y));
	}
	return true;
}

bool InstrumentClipScene::kit_row_delete(bool on, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || !clip_.has_value() || ports_->clip_rows == nullptr || ports_->clip_edits == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	const bool kit = screen.has_value() && screen->kit;
	// Legacy's notes-pressed mode, edit pads held and nothing else, takes SAVE whether or not it deletes
	if (s->count() > 0 && !s->auditioning() && !state_.session_held && !ctx.held.has(ButtonId::Load)) {
		if (!on || s->count() != 1 || !kit || screen->kit_rows < 2) {
			return true;
		}
		for (size_t i = 0; i < s->presses().size(); ++i) {
			if (!s->presses()[i].has_value()) {
				continue;
			}
			const std::optional<services::EditPress> press = s->release(static_cast<services::PressSlot>(i));
			state_.press_widths[i] = 0;
			if (!press.has_value()) {
				break;
			}
			if (ports_->drum_creator != nullptr) {
				ports_->drum_creator->delete_row(press->row, press->y);
			}
			break;
		}
		return true;
	}
	if (s->count() == 0 && ctx.held.has(ButtonId::Shift) && ctx.held.has(ButtonId::Kit) && kit
	    && bind::read_device_flag(ports_->device,
	                              project::device_path::feature(project::Feature::DELETE_UNUSED_KIT_ROWS))) {
		if (on) {
			services::show_row_sweep(ports_->clip_edits->delete_unused_kit_rows(clip));
		}
		return true;
	}
	return false;
}

bool InstrumentClipScene::randomize_pad(uint8_t x, uint8_t y, const UiContext& ctx) {
	if (x != 15 || y != 2 || !ctx.held.has(ButtonId::Load) || !clip_.has_value() || ports_->clip_rows == nullptr
	    || ports_->drum_creator == nullptr) {
		return false;
	}
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(*clip_);
	if (!screen.has_value() || !screen->kit
	    || !bind::read_device_flag(ports_->device, project::device_path::feature(project::Feature::DRUM_RANDOMIZER))) {
		return false;
	}
	const bool walking = ports_->drum_creator->randomize(*clip_);
	// The gesture ends LOAD's hold, randomizing or not, so its release opens no song browser
	if (controls_ != nullptr) {
		controls_->end_load_save_hold();
	}
	return walking;
}

bool InstrumentClipScene::scroll_vertical(int8_t offset, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	if (!clip_.has_value() || s == nullptr || ctx.held.has(ButtonId::XEnc) || ctx.held.has(ButtonId::YEnc)
	    || ctx.held.has(ButtonId::Shift)) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	// Legacy scrolls with nothing, notes, auditions or a count-in going on, or the drag: not under MIDI learn
	if (state_.new_kit_row || state_.x_mode || state_.session_held || ctx.held.has(ButtonId::Load)
	    || ctx.held.has(ButtonId::Save) || quantize_.running() || (learn_ != nullptr && learn_->active())) {
		return true;
	}
	if (s->turns_blocked(services::TurnAxis::VERTICAL) && (s->count() != 0 || s->auditioning())) {
		return true;
	}
	if (state_.dragging_kit_row) {
		const std::optional<services::SelectedRow> selected = s->selected_row();
		const auto* row = selected.has_value() ? std::get_if<project::NoteRowAddress>(&selected->row) : nullptr;
		if (row != nullptr && ports_->clip_edits != nullptr) {
			(void)ports_->clip_edits->move_kit_row(*row, offset);
		}
		return true;
	}
	if (ports_->note_row_edits != nullptr) {
		const bind::RowScroll scrolled = ports_->note_row_edits->scroll_rows(clip, offset);
		services::show_error(scrolled.error);
		if (services::NoteEditSession* named = session(); named != nullptr) {
			services::show_shown(*named, scrolled.shown);
		}
		follow_scroll_auditions(clip);
	}
	return true;
}

void InstrumentClipScene::follow_scroll_auditions(project::ClipAddress clip) {
	services::NoteEditSession* s = session();
	if (s == nullptr || !s->auditioning() || ports_->velocity_facts == nullptr) {
		return;
	}
	// Each held pad auditions the row now under it, as legacy sounds the scrolled-to notes; the selected one last, so
	// it stays selected
	const std::optional<services::SelectedRow> selected = s->selected_row();
	const std::bitset<services::kNoteRowsOnScreen> held = s->auditioned_rows();
	for (uint8_t y = 0; y < services::kNoteRowsOnScreen; ++y) {
		if (held[y] && (!selected.has_value() || selected->y != y)) {
			s->audition_press(y, ports_->velocity_facts->row_at(clip, y));
		}
	}
	if (selected.has_value() && selected->y < held.size() && held[selected->y]) {
		s->audition_press(selected->y, ports_->velocity_facts->row_at(clip, selected->y));
	}
}

} // namespace deluge::ui::scenes::instrument_clip
