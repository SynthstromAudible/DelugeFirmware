/// @file
/// @brief The instrument clip scene's mute and audition pads, and the encoders that edit an auditioned row.
///
/// | Held | Input | Arm |
/// |---|---|---|
/// | LEARN | mute or audition pad | the pad learned (`learn_mute_pad`, `learn_audition_pad`) |
/// | SAVE | audition pad down | the row's kit row saved |
/// | nothing, or an audition | audition pad | `NoteHolds::audition`, silent with SHIFT; the release ends it |
/// | nothing, or an audition | mute pad down | `NoteRowEdits::mute_pad` |
/// | an audition only | horizontal turn | the row's length; with X held, its rotation |
/// | an audition only | vertical turn, Y held | the row's euclidean events |
/// | an audition only | select turn | the row's probability or iterance |
/// | an audition only | Y pressed | the euclidean count shown; its release takes it down |
/// | an audition | X released | the rotation's release stamped |
///
/// Held notes, or SESSION, refuse an audition or mute press; their releases always end their holds.

#include "project/note_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/notice_queue.h"
#include "ui/scenes/services/auditions.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_turns.h"
#include "ui/scenes/services/row_edit_notices.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

namespace {

Result repainted() {
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

} // namespace

bool InstrumentClipScene::auditioning_only(const UiContext& ctx, std::optional<ButtonId> pressed) const {
	const services::NoteEditSession* s = session();
	const auto held = [&](ButtonId b) { return b != pressed && ctx.held.has(b); };
	// The auditioning mode exactly, which a record count-in beside it broke.
	return s != nullptr && s->auditioning() && s->count() == 0 && !state_.session_held && !held(ButtonId::Load)
	       && !held(ButtonId::Save) && !quantize_.running() && !bind::engine_mode_active(ports_);
}

std::optional<project::RowAddress> InstrumentClipScene::auditioned_row() const {
	const services::NoteEditSession* s = session();
	const std::optional<services::SelectedRow> selected = s != nullptr ? s->selected_row() : std::nullopt;
	return selected.transform([](const services::SelectedRow& r) { return r.row; });
}

bool InstrumentClipScene::reorder_auditioned_kit_rows() {
	services::NoteEditSession* s = session();
	if (!clip_.has_value() || s == nullptr || ports_->audition_voices == nullptr || ports_->clip_edits == nullptr
	    || !ports_->audition_voices->facts(*clip_).kit) {
		return false;
	}
	const std::optional<services::SelectedRow> selected = s->selected_row();
	if (!selected.has_value()) {
		return false;
	}
	const auto* onto = std::get_if<project::NoteRowAddress>(&selected->row);
	if (onto == nullptr) {
		return false;
	}
	// The lowest other row held is the one moved
	const std::bitset<services::kNoteRowsOnScreen> held = s->auditioned_rows();
	for (uint8_t y = 0; y < services::kNoteRowsOnScreen; ++y) {
		if (!held[y] || y == selected->y) {
			continue;
		}
		const std::optional<project::RowAddress> other = s->auditioned_row(y);
		const auto* moved = other.has_value() ? std::get_if<project::NoteRowAddress>(&*other) : nullptr;
		if (moved == nullptr) {
			continue;
		}
		const project::NoteRowAddress from = *moved;
		const project::NoteRowAddress to = *onto;
		services::Auditions{*s, *ports_->audition_voices}.cancel_all(*clip_);
		if (ports_->clip_notes != nullptr) {
			ports_->clip_notes->set_auditioning(false);
		}
		(void)ports_->clip_edits->reorder_kit_row(from, to);
		return true;
	}
	return false;
}

Result InstrumentClipScene::sidebar_pad(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.velocity != 0;
	services::NoteEditSession* s = session();
	if (!clip_ || s == nullptr || ports_->velocity_facts == nullptr) {
		return repainted();
	}
	const project::ClipAddress clip = *clip_;
	const project::RowAddress row = ports_->velocity_facts->row_at(clip, event.y);
	// Learning only while the learn mode is on: LEARN pressed over a held pad starts none (`View::startMIDILearn`)
	const bool learning = ctx.held.has(ButtonId::Learn) && (learn_ == nullptr || learn_->active());
	// Held notes or SESSION take no new mute or audition press.
	const bool refused = on && (s->count() != 0 || state_.session_held);
	if (event.x == kMuteColumn) {
		if (learning) {
			if (ports_->clip_commands != nullptr) {
				ports_->clip_commands->learn_mute_pad(row, on);
			}
			return repainted();
		}
		// SESSION held: the release runs the row's song macro, with the two buttons it reads
		if (state_.session_held) {
			if (bind::SessionMacros* m = bind::port_of(ports_, &bind::Ports::macros);
			    m != nullptr && !on && event.y < bind::SessionMacros::kSlots) {
				m->activate(event.y, {.affect_entire = ctx.held.has(ButtonId::AffectEntire), .shift = ctx.shift});
			}
			return repainted();
		}
		if (kit_row_drag_pad(event.y, on, ctx)) {
			return repainted();
		}
		// Legacy's mute-pad modes: none, an audition, stutter; every other hold refuses the press, a record count-in
		// too
		if (on && !refused && !bind::engine_mode_active(ports_) && !ctx.held.has(ButtonId::XEnc)
		    && !ctx.held.has(ButtonId::Load) && !ctx.held.has(ButtonId::Save) && !state_.new_kit_row.has_value()
		    && !state_.dragging_kit_row && !state_.scale_pressed_ms.has_value() && ports_->note_row_edits != nullptr) {
			ports_->note_row_edits->mute_pad(row);
		}
		return repainted();
	}
	if (learning) {
		if (ports_->clip_commands != nullptr) {
			ports_->clip_commands->learn_audition_pad(row, on);
		}
		return repainted();
	}
	if (on && scale_root_pad(event.y, ctx)) {
		return repainted();
	}
	if (ctx.held.has(ButtonId::Save)) {
		if (const auto* named = std::get_if<project::NoteRowAddress>(&row);
		    on && named != nullptr && ports_->clip_commands != nullptr) {
			// The browser it opens takes the SAVE hold, so the button's release saves nothing. The hold ended is the
			// one the press was made under: opening the browser installs its guest's services, controls included
			services::GlobalControls* const holding = controls_;
			if (ports_->clip_commands->save_kit_row(*named) && holding != nullptr) {
				holding->end_load_save_hold();
			}
		}
		return repainted();
	}
	if (refused) {
		return repainted();
	}
	set_dragging(false);
	if (creator_pad(event.y, on, ctx)) {
		return repainted();
	}
	const Result r = audition(clip, event.y, event.velocity, ctx);
	if (!on) {
		quantize_released(clip);
	}
	return r;
}

Result InstrumentClipScene::audition(project::ClipAddress clip, uint8_t y, uint8_t velocity, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (ports_->audition_voices == nullptr || s == nullptr) {
		return repainted();
	}
	services::Auditions auditions{*s, *ports_->audition_voices};
	const bind::AuditionPress press{.clip = clip,
	                                .y = y,
	                                .on = velocity != 0,
	                                .velocity =
	                                    velocity == bind::kDefaultStrike ? std::nullopt : std::optional{velocity},
	                                .silent = ctx.shift};
	const services::AuditionOutcome done = auditions.press(press);
	if (ports_->clip_notes != nullptr) {
		// The UI's auditioning mode while a row is auditioned, which the global buttons and the menus decide from.
		ports_->clip_notes->set_auditioning(s->auditioning());
	}
	auditions.show(press, done, /*again=*/false);
	// After the drum's selection, which resets the LEDs.
	if (done.alert_session && controls_ != nullptr) {
		controls_->alert_session(ctx.now_ms);
	}
	return repainted();
}

bool InstrumentClipScene::audition_horizontal(int8_t offset, const UiContext& ctx) {
	const std::optional<project::RowAddress> row = auditioning_only(ctx) ? auditioned_row() : std::nullopt;
	if (!row || ports_->note_row_edits == nullptr) {
		return false;
	}
	if (ctx.held.has(ButtonId::XEnc)) {
		services::show_rotation(ports_->note_row_edits->rotate(*row, offset));
	}
	else if (!sliding()) {
		// `main` takes the length turn only while auditioning is its one UI mode: while the screen slides to the row's
		// end, a turn does nothing
		change_row_length(*row, offset, ctx.now_ms);
	}
	return true;
}

void InstrumentClipScene::change_row_length(const project::RowAddress& row, int8_t offset, uint32_t now_ms) {
	if (ports_->note_row_edits == nullptr) {
		return;
	}
	// The host scrolls the song's view to the row's end, or back from past it: the screen follows
	const int32_t before_scroll = timeline_.x_scroll;
	const uint32_t before_zoom = timeline_.x_zoom;
	services::show_row_steps(ports_->note_row_edits->change_length(row, offset, now_ms));
	adopt_navigation();
	(void)timeline::slide_to(slides_, before_scroll, before_zoom, timeline_.x_scroll, timeline_.x_zoom);
}

bool InstrumentClipScene::audition_vertical(int8_t offset, const UiContext& ctx) {
	if (!ctx.held.has(ButtonId::YEnc) || ctx.held.has(ButtonId::XEnc) || !auditioning_only(ctx)) {
		return false;
	}
	if (const std::optional<project::RowAddress> row = auditioned_row(); row && ports_->note_row_edits != nullptr) {
		services::show_events(ports_->note_row_edits->change_euclidean_events(*row, offset));
	}
	return true;
}

bool InstrumentClipScene::audition_select(int8_t offset, const UiContext& ctx) {
	if (!auditioning_only(ctx) || ctx.held.has(ButtonId::XEnc) || ctx.held.has(ButtonId::SelectEnc)) {
		return false;
	}
	const std::optional<project::RowAddress> row = auditioned_row();
	services::NoteEditSession* s = session();
	if (row && s != nullptr && ports_->note_edits != nullptr) {
		if (const std::optional<project::RowParam> param = s->readout().row_probability_or_iterance(offset)) {
			services::turn_row(*ports_->note_edits, *s, *row,
			                   {.param = *param, .offset = offset, .through_custom = false});
		}
	}
	return true;
}

bool InstrumentClipScene::audition_button(ButtonId button, bool on, const UiContext& ctx) {
	services::NoteEditSession* s = session();
	if (s == nullptr || !s->auditioning()) {
		return false;
	}
	if (button == ButtonId::XEnc) {
		// X's release ends a rotation.
		if (!on) {
			s->horizontal_released(ctx.now_ms);
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
		return !on;
	}
	if (s->count() != 0) {
		return false;
	}
	if (button == ButtonId::YEnc && auditioning_only(ctx)) {
		if (!on) {
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
		else if (reorder_auditioned_kit_rows()) {
			// Another audition's row moved onto the selected one's place
		}
		else if (const std::optional<project::RowAddress> row = auditioned_row();
		         row && ports_->note_row_edits != nullptr) {
			// The count shown; nothing changes.
			services::show_events(ports_->note_row_edits->change_euclidean_events(*row, 0));
		}
		return true;
	}
	return false;
}

} // namespace deluge::ui::scenes::instrument_clip
