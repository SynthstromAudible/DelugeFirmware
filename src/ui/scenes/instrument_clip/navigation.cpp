/// @file
/// @brief The instrument clip scene's scroll, zoom, transposes, colour, quantize, clipboard, double and triplets.
///
/// | Gesture                                     | Effect                                                             |
/// |---------------------------------------------|--------------------------------------------------------------------|
/// | horizontal turn                             | the view scrolled a screen; its position shown                     |
/// | X held + horizontal turn                    | the view zoomed, its level shown                                   |
/// | SHIFT + horizontal turn                     | the clip's length a square longer or shorter                       |
/// | Y held + horizontal turn                    | the clip's notes and automation shifted a square                   |
/// | X pressed                                   | the zoom level shown until X is let go                             |
/// | SHIFT + X                                   | zoomed out to the whole clip, or once there, the clip doubled      |
/// | SHIFT + CROSS SCREEN + X                    | the copied notes pasted over the screen, the notes kept            |
/// | LEARN + X / SHIFT + LEARN + X               | the screen's notes copied / pasted over the screen's               |
/// | SAVE or LOAD held + X                       | the hold ended; the clip's pattern saved, or a pattern loaded      |
/// | X held + vertical turn                      | the screen's notes transposed in the key (an octave with Y held)   |
/// | Y held + vertical turn                      | the clip's key transposed                                          |
/// | SHIFT + vertical turn                       | the clip's colours, or a kit's auditioned rows' colours            |
/// | tempo turn over held auditions              | quantize starts; further turns quantize, or humanize turning left  |
/// | tempo turn with its button held             | the same over every row of the clip                                |
/// | TRIPLETS                                    | the triplets view toggled                                          |
///
/// The scroll and zoom slide from the pads as they were, as `PadLEDs` slides them.

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "project/features.h"
#include "project/note_params.h"
#include "project/timeline_limits.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/services/clip_controls.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/clipboard_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_turns.h"
#include "ui/scenes/services/quantize_gesture.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::UiContext;

bool InstrumentClipScene::navigation_idle(const UiContext& ctx) const {
	// Legacy's isNoUIModeActive, as this scene's holds stand for its modes, and a record count-in's and a stem export's
	const services::NoteEditSession* s = session();
	return idle_but_auditions(ctx.now_ms) && !s->auditioning() && !bind::engine_mode_active(ports_);
}

bool InstrumentClipScene::idle_but_auditions(uint32_t now_ms) const {
	const services::NoteEditSession* s = session();
	return s != nullptr && s->count() == 0 && !state_.x_mode && !state_.session_held && !state_.new_kit_row
	       && !state_.dragging_kit_row && !state_.scale_pressed_ms && !quantize_.running() && !collapsing(now_ms)
	       && (learn_ == nullptr || !learn_->active())
	       && (controls_ == nullptr || (!controls_->holding_load() && !controls_->holding_save()));
}

void InstrumentClipScene::publish_timeline(int32_t before_scroll, uint32_t before_zoom) {
	if (ports_ != nullptr && ports_->clip_writes != nullptr) {
		ports_->clip_writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
	}
	(void)timeline::slide_to(slides_, before_scroll, before_zoom, timeline_.x_scroll, timeline_.x_zoom);
}

void InstrumentClipScene::show_zoom_level() const {
	if (model_ != nullptr) {
		timeline::show_zoom_level(timeline_.x_zoom, model_->transport.input_tick_magnitude());
	}
}

void InstrumentClipScene::show_bars_and_beats(uint32_t ticks, bool count_from_one) const {
	if (model_ != nullptr) {
		timeline::show_bars_and_beats(ticks, count_from_one, model_->transport.input_tick_magnitude());
	}
}

uint32_t InstrumentClipScene::square_ticks() const {
	return static_cast<uint32_t>(timeline_.pos_from_square(1) - timeline_.pos_from_square(0));
}

bind::ClipWindow InstrumentClipScene::shown_window() const {
	return {.clip = clip_.value_or(project::ClipAddress{}),
	        .start = timeline_.pos_from_square(0),
	        .end = timeline_.pos_from_square(kMainColumns)};
}

bool InstrumentClipScene::nav_horizontal(int8_t offset, const UiContext& ctx) {
	if (!clip_.has_value() || ports_ == nullptr || ports_->clip_rows == nullptr) {
		return false;
	}
	const services::NoteEditSession* s = session();
	if (s == nullptr || s->count() != 0 || s->auditioning() || slides_.running()) {
		return true;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	if (!screen.has_value()) {
		return true;
	}
	const bool idle = navigation_idle(ctx);
	const bool y_held = ctx.held.has(ButtonId::YEnc);
	// X held alone: the mode legacy's zoom asks for exclusively, which a count-in beside it broke
	const bool x_alone = state_.x_mode && !state_.session_held && !state_.new_kit_row && !quantize_.running()
	                     && !bind::engine_mode_active(ports_);
	if (idle && ctx.shift && !y_held) {
		length_turn(offset, *screen);
	}
	else if ((idle && y_held) || (x_alone && ctx.held.has(ButtonId::Clip))) {
		if (ports_->clip_writes != nullptr) {
			(void)ports_->clip_writes->shift_clip_horizontally(clip, offset * static_cast<int32_t>(square_ticks()));
		}
	}
	else if (x_alone) {
		const int32_t before_scroll = timeline_.x_scroll;
		const uint32_t before_zoom = timeline_.x_zoom;
		if (timeline_.zoom(offset, screen->max_zoom, ctx.now_ms) == timeline::ZoomOutcome::Zoomed) {
			publish_timeline(before_scroll, before_zoom);
			show_zoom_level();
		}
	}
	else if (idle && !ctx.shift) {
		const int32_t before_scroll = timeline_.x_scroll;
		if (timeline_.scroll(offset, screen->max_length)) {
			publish_timeline(before_scroll, timeline_.x_zoom);
		}
		show_bars_and_beats(static_cast<uint32_t>(timeline_.x_scroll), true);
	}
	return true;
}

void InstrumentClipScene::length_turn(int8_t offset, const bind::ClipScreenFacts& screen) {
	bind::ClipWrites* writes = ports_->clip_writes;
	if (writes == nullptr || !clip_.has_value()) {
		return;
	}
	const project::ClipAddress clip = *clip_;
	const auto old_length = static_cast<int32_t>(screen.loop_length);
	const int32_t before_scroll = timeline_.x_scroll;
	const uint32_t before_zoom = timeline_.x_zoom;
	// Not yet at the clip's end: the view goes there first
	if (timeline_.scroll_right_to_end_of_length_if_necessary(old_length)) {
		publish_timeline(before_scroll, before_zoom);
		return;
	}
	bool right_on_square = false;
	const int32_t end_square = timeline_.square_from_pos(old_length, &right_on_square);
	int32_t new_length = 0;
	if (offset > 0) {
		new_length = timeline_.pos_from_square(end_square) + timeline_.length_extend_amount(end_square);
		if (new_length > project::kMaxSequenceLength) {
			return;
		}
	}
	else {
		new_length = right_on_square ? old_length - timeline_.length_chop_amount(end_square)
		                             : timeline_.pos_from_square(end_square);
		if (new_length <= 0) {
			return;
		}
	}
	(void)writes->resize_clip(clip, new_length);
	if (offset > 0) {
		(void)timeline_.scroll_right_to_end_of_length_if_necessary(new_length);
	}
	else if (!timeline_.scroll_left_if_too_far_right(new_length)) {
		const std::optional<bind::ClipScreenFacts> after = ports_->clip_rows->screen(clip);
		(void)timeline_.zoom_to_max(after.has_value() ? after->max_zoom : screen.max_zoom, true);
	}
	publish_timeline(before_scroll, before_zoom);
	show_bars_and_beats(static_cast<uint32_t>(new_length), false);
	writes->set_undo_scroll_after(clip, timeline_.x_scroll);
}

bool InstrumentClipScene::x_press(const UiContext& ctx) {
	if (!clip_.has_value() || ports_ == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	// LEARN: the screen's notes copied, or with SHIFT pasted over it; X's own mode is not entered
	if (ctx.held.has(ButtonId::Learn)) {
		if (ports_->note_clipboard != nullptr) {
			if (ctx.shift) {
				services::show_paste(ports_->note_clipboard->paste_notes(shown_window(), /*overwrite=*/true),
				                     services::ClipboardWhat::Notes);
			}
			else {
				services::show_copy(ports_->note_clipboard->copy_notes(shown_window(), /*selected_drum_only=*/false),
				                    services::ClipboardWhat::Notes);
			}
		}
		return true;
	}
	const services::NoteEditSession* s = session();
	const bool notes_alone = s != nullptr && s->count() != 0 && !s->auditioning();
	if (ctx.shift && !notes_alone) {
		if (navigation_idle(ctx)) {
			shift_x_press(clip, ctx);
		}
		return false;
	}
	// SAVE or LOAD held: the press ends the hold and opens the clip's pattern browser
	if (bind::ClipScreen* pattern_screen = ports_->clip_screen; pattern_screen != nullptr) {
		const bind::SaveLoadHold hold = save_load_hold();
		if (hold != bind::SaveLoadHold::None) {
			end_save_load_hold();
			const std::optional<bind::ClipScreenFacts> facts =
			    ports_->clip_rows != nullptr ? ports_->clip_rows->screen(clip) : std::nullopt;
			services::open_pattern_browser(*pattern_screen, hold, ctx, facts && facts->affect_entire);
			return true;
		}
	}
	// The zoom level while nothing else is held
	if (navigation_idle(ctx)) {
		show_zoom_level();
	}
	return false;
}

void InstrumentClipScene::shift_x_press(project::ClipAddress clip, const UiContext& ctx) {
	if (ctx.held.has(ButtonId::CrossScreen)) {
		if (ports_->note_clipboard != nullptr) {
			services::show_paste(ports_->note_clipboard->paste_notes(shown_window(), /*overwrite=*/false),
			                     services::ClipboardWhat::Notes);
		}
		return;
	}
	const std::optional<bind::ClipScreenFacts> screen =
	    ports_->clip_rows != nullptr ? ports_->clip_rows->screen(clip) : std::nullopt;
	const int32_t before_scroll = timeline_.x_scroll;
	const uint32_t before_zoom = timeline_.x_zoom;
	if (screen.has_value() && timeline_.zoom_to_max(screen->max_zoom)) {
		publish_timeline(before_scroll, before_zoom);
		show_zoom_level();
	}
	else if (ports_->clip_commands != nullptr) {
		const bind::DoubleResult doubled = ports_->clip_commands->double_length(clip);
		services::show_double(doubled);
		if (doubled) {
			// The doubled clip is shown whole: the host zooms the song's view out to it
			adopt_navigation();
			(void)timeline::slide_to(slides_, before_scroll, before_zoom, timeline_.x_scroll, timeline_.x_zoom);
		}
	}
}

bind::SaveLoadHold InstrumentClipScene::save_load_hold() const {
	// The host's hold under a legacy root, the global controls' under this scene
	if (const bind::ClipScreen* screen = ports_ != nullptr ? ports_->clip_screen : nullptr; screen != nullptr) {
		if (const bind::SaveLoadHold host = screen->hold(); host != bind::SaveLoadHold::None) {
			return host;
		}
	}
	if (controls_ == nullptr) {
		return bind::SaveLoadHold::None;
	}
	if (controls_->holding_save()) {
		return bind::SaveLoadHold::Save;
	}
	return controls_->holding_load() ? bind::SaveLoadHold::Load : bind::SaveLoadHold::None;
}

void InstrumentClipScene::end_save_load_hold() {
	if (bind::ClipScreen* screen = ports_ != nullptr ? ports_->clip_screen : nullptr;
	    screen != nullptr && screen->hold() != bind::SaveLoadHold::None) {
		screen->end_hold();
	}
	if (controls_ != nullptr) {
		controls_->end_load_save_hold();
	}
}

void InstrumentClipScene::triplets_button() {
	timeline_.toggle_triplets();
	if (ports_ != nullptr && ports_->clip_writes != nullptr) {
		ports_->clip_writes->set_triplets(timeline_.triplets_on, timeline_.triplets_level);
	}
}

bool InstrumentClipScene::nav_vertical(int8_t offset, const UiContext& ctx) {
	if (!clip_.has_value() || ports_ == nullptr || ports_->clip_rows == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const std::optional<bind::ClipScreenFacts> screen = ports_->clip_rows->screen(clip);
	if (!screen.has_value()) {
		return false;
	}
	if (ctx.held.has(ButtonId::XEnc)) {
		// The screen's notes along the key, an octave with Y held; a kit has no key
		if (!screen->kit && ports_->clip_edits != nullptr) {
			(void)ports_->clip_edits->transpose_screen(
			    clip, timeline_.x_scroll, timeline_.x_scroll + static_cast<int32_t>(timeline_.x_zoom * kMainColumns),
			    offset, ctx.held.has(ButtonId::YEnc));
		}
		return true;
	}
	if (ctx.held.has(ButtonId::YEnc)) {
		if (navigation_idle(ctx) && !screen->kit && ports_->clip_commands != nullptr) {
			(void)ports_->clip_commands->transpose_key(clip, offset);
		}
		return true;
	}
	if (ctx.shift) {
		shift_colour(offset, *screen, ctx);
		return true;
	}
	return false;
}

void InstrumentClipScene::shift_colour(int8_t offset, const bind::ClipScreenFacts& screen, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || !clip_.has_value()) {
		return;
	}
	const project::ClipAddress clip = *clip_;
	if (s->auditioning()) {
		// A colour turn under an audition is a row edit: the audition's release closes the step it joins
		s->mark_row_edited();
		if (s->turns_blocked(services::TurnAxis::VERTICAL)) {
			return;
		}
		if (screen.kit) {
			if (ports_->note_row_edits != nullptr) {
				for (uint8_t y = 0; y < services::kNoteRowsOnScreen; ++y) {
					if (const std::optional<project::RowAddress> row = s->auditioned_row(y)) {
						ports_->note_row_edits->shift_colour(*row, offset);
					}
				}
			}
			return;
		}
	}
	else if (!navigation_idle(ctx)) {
		return;
	}
	if (ports_->clip_edits != nullptr) {
		ports_->clip_edits->shift_colour(clip, offset);
	}
}

bool InstrumentClipScene::quantize_feature() const {
	return ports_ != nullptr
	       && bind::read_device_flag(ports_->device, project::device_path::feature(project::Feature::QUANTIZE));
}

bool InstrumentClipScene::takes_tempo_turn() const {
	if (!quantize_feature() || !clip_.has_value() || ports_ == nullptr || ports_->clip_edits == nullptr) {
		return false;
	}
	const services::NoteEditSession* s = session();
	return s != nullptr && (quantize_.running() || s->auditioning());
}

bool InstrumentClipScene::takes_tempo_press() const {
	const services::NoteEditSession* s = session();
	return s != nullptr && s->auditioning() && quantize_feature();
}

bool InstrumentClipScene::tempo_turn(int8_t offset, const UiContext& ctx) {
	const std::optional<project::ClipAddress> clip = clip_;
	if (!clip || !takes_tempo_turn()) {
		return false;
	}
	quantize_.tempo_turn(
	    offset, ctx.held.has(ButtonId::TempoEnc) ? services::QuantizeReach::All : services::QuantizeReach::Held, *clip,
	    *session(), square_ticks(), *ports_->clip_edits, ports_->clip_commands);
	return true;
}

bool InstrumentClipScene::tempo_button() {
	// Over an audition the press is how quantize-all starts: its hint, not the tempo, shown again on the release
	if (!takes_tempo_press()) {
		return false;
	}
	base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_HUMANIZE_OR_QUANTIZE_ALL));
	return true;
}

bool InstrumentClipScene::sync_scaling_fill(bool on, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (!on || s == nullptr || ports_ == nullptr || ports_->note_edits == nullptr
	    || s->owner() == services::NoteSurface::MENU_NOTE || s->owner() == services::NoteSurface::MENU_NOTE_ROW
	    || bind::read_device<project::SyncScalingAction>(
	           ports_->device, project::device_path::feature(project::Feature::SYNC_SCALING_ACTION))
	           != project::SyncScalingAction::FILL) {
		return false;
	}
	if (s->count() != 0) {
		const auto held = s->note_targets();
		services::turn_notes(*ports_->note_edits, *s, std::span{held.begin(), held.end()},
		                     {.param = project::NoteParam::FILL, .offset = 1});
		return true;
	}
	if (const std::optional<project::RowAddress> row = auditioning_only(ctx) ? auditioned_row() : std::nullopt) {
		services::turn_row(*ports_->note_edits, *s, *row, {.param = project::RowParam::FILL, .offset = 1});
		return true;
	}
	return false;
}

void InstrumentClipScene::cross_screen_button(bool on, const UiContext& ctx) {
	if (!on && !ctx.press_used_up(ButtonId::CrossScreen) && navigation_idle(ctx) && clip_.has_value()
	    && ports_ != nullptr && ports_->clip_edits != nullptr) {
		ports_->clip_edits->toggle_wrap_editing(*clip_, std::nullopt);
	}
}

void InstrumentClipScene::quantize_released(project::ClipAddress clip) {
	const services::NoteEditSession* s = session();
	if (quantize_.running() && ports_ != nullptr && ports_->clip_commands != nullptr) {
		quantize_.release(clip, s != nullptr && s->auditioning(), *ports_->clip_commands);
	}
}

} // namespace deluge::ui::scenes::instrument_clip
