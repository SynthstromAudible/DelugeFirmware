/// @file
/// @brief The instrument clip scene's mode switches and menu editors.
///
/// | Gesture                                     | Effect                                                             |
/// |---------------------------------------------|--------------------------------------------------------------------|
/// | SESSION pressed from rest                   | the song-button hold: a mute pad's release runs a song macro       |
/// | SESSION released before the short press     | the session, or the arranger the clip came from                    |
/// | CLIP at rest                                | the clip's automation view                                         |
/// | KEYBOARD at rest                            | the keyboard screen                                                |
/// | SELECT with notes held                      | the note editor on the left-most held note                         |
/// | SELECT with one row auditioned              | the note-row editor on it                                          |
/// | anything else                               | the clip screens' own arms (`ClipControls`)                        |

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::instrument_clip {

using shell::ButtonId;
using shell::UiContext;

bool InstrumentClipScene::mode_button(ButtonId b, bool on, const UiContext& ctx) {
	if (!clip_.has_value() || ports_ == nullptr) {
		return false;
	}
	const project::ClipAddress clip = *clip_;
	const bool idle = navigation_idle(ctx);
	bind::RootViews* views = ports_->root_views;
	switch (b) {
	case ButtonId::Session:
		session_button(on, ctx);
		return true;
	case ButtonId::Clip:
		if (on && idle && views != nullptr) {
			views->to_automation(bind::AutomationEntry{});
		}
		return true;
	case ButtonId::Keyboard:
		if (on && idle && views != nullptr) {
			views->to_keyboard();
		}
		return true;
	case ButtonId::SelectEnc:
		// SHIFT or not, as legacy's view takes SELECT over held notes or auditions before the clip screen's arms
		if (on && select_opens_editor(clip)) {
			return true;
		}
		break;
	default:
		break;
	}
	// The clip screens' own arms, as legacy's view falls through to `InstrumentClipMinder`
	const bind::KeyboardFacts* facts = ports_->keyboard;
	const std::optional<bind::KeyboardClip> keyboard_clip = facts != nullptr ? facts->current() : std::nullopt;
	// A MIDI CC being chosen is a UI mode of legacy's, so these arms wait for it to end
	const bind::ClipScreen* const clip_screen = ports_->clip_screen;
	const bool choosing_cc = clip_screen != nullptr && clip_screen->selecting_midi_cc();
	return keyboard_clip.has_value() && clip_controls_.button(b, on, ctx, *keyboard_clip, idle && !choosing_cc);
}

bool InstrumentClipScene::preset_select(int8_t offset, const UiContext& ctx) {
	const services::NoteEditSession* s = session();
	// The held gestures' turns are theirs, taken or refused, as legacy's view takes them before its minder
	if (!clip_ || (s != nullptr && (s->count() != 0 || s->auditioning())) || state_.new_kit_row.has_value()) {
		return false;
	}
	// Legacy's minder changes presets only with no UI mode on; its scale exit runs whatever the mode
	if (navigation_idle(ctx)) {
		clip_controls_.select_turn(offset, ctx);
	}
	const bind::ClipRowFacts* facts = ports_->clip_rows;
	const std::optional<bind::ClipScreenFacts> screen = facts != nullptr ? facts->screen(*clip_) : std::nullopt;
	if (screen && screen->transpose_control && screen->scale_mode && ports_->clip_edits != nullptr) {
		(void)ports_->clip_edits->exit_scale_mode(*clip_, bind::ScalePresentation::ClipScreen);
	}
	return true;
}

void InstrumentClipScene::session_button(bool on, const UiContext& ctx) {
	if (on) {
		// Held only when pressed from rest, as legacy enters its song-button mode only from none
		if (navigation_idle(ctx)) {
			state_.session_held = true;
			state_.session_pressed_ms = ctx.now_ms;
		}
		return;
	}
	if (!state_.session_held) {
		return;
	}
	state_.session_held = false;
	// Held past the short press, the release only ends the hold
	if (ctx.now_ms - state_.session_pressed_ms >= timeline::kShortPressMs) {
		return;
	}
	if (ports_->root_views != nullptr) {
		ports_->root_views->to_session_or_arranger();
	}
}

bool InstrumentClipScene::select_opens_editor(project::ClipAddress clip) {
	const services::NoteEditSession* s = session();
	if (s == nullptr || ports_->clip_commands == nullptr || state_.x_mode || state_.session_held) {
		return false;
	}
	// Only the notes' or the audition's own mode is on: `main` tests the mode for equality, so a quantize turn running
	// over held auditions, a kit row dragged, a held SCALE or a record count-in leaves SELECT to the clip screen's arm.
	if (bind::engine_mode_active(ports_)) {
		return false;
	}
	if (quantize_.running() || state_.dragging_kit_row || state_.new_kit_row.has_value()
	    || state_.scale_pressed_ms.has_value()) {
		return false;
	}
	// Notes held alone: the note editor; one or more rows auditioned alone: the note-row editor, which refuses more
	// than one. Either refusal goes on to the clip screen's arm.
	if (s->count() != 0 && !s->auditioning()) {
		return open_note_editor(clip);
	}
	if (s->auditioning() && s->count() == 0) {
		return open_note_row_editor(clip, /*play_direction=*/false);
	}
	return false;
}

} // namespace deluge::ui::scenes::instrument_clip
