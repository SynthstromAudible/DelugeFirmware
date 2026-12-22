#include "ui/scenes/services/clip_controls.h"

#include "project/track_kind.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/led_frame.h"
import std.compat;

namespace deluge::ui::scenes::services {

namespace {

using project::TrackKind;
using shell::ButtonId;

constexpr widgets::core::LedState kOff{widgets::core::LedState::Kind::Off, 0, 0};
constexpr widgets::core::LedState kOn{widgets::core::LedState::Kind::On, 0, 0};

constexpr widgets::core::LedId led(ButtonId b) {
	return static_cast<widgets::core::LedId>(b);
}

/// @brief The instrument button for @p kind.
constexpr ButtonId button_of(TrackKind kind) {
	switch (kind) {
	case TrackKind::KIT:
		return ButtonId::Kit;
	case TrackKind::MIDI_OUT:
		return ButtonId::Midi;
	case TrackKind::CV:
		return ButtonId::Cv;
	default:
		return ButtonId::Synth;
	}
}

bool is_mod_encoder(ButtonId b) {
	return b == ButtonId::ModEnc0 || b == ButtonId::ModEnc1;
}

} // namespace

void open_pattern_browser(bind::ClipScreen& screen, bind::SaveLoadHold hold, const shell::UiContext& ctx,
                          bool affect_entire) {
	switch (hold) {
	case bind::SaveLoadHold::Save:
		show_pattern_refusal(screen.open_pattern_save(affect_entire));
		break;
	case bind::SaveLoadHold::Load: {
		bind::PatternPaste paste = bind::PatternPaste::Plain;
		if (ctx.held.has(ButtonId::CrossScreen)) {
			paste = bind::PatternPaste::NoOverwrite;
		}
		else if (ctx.held.has(ButtonId::Scale)) {
			paste = bind::PatternPaste::NoScaling;
		}
		show_pattern_refusal(screen.open_pattern_load(paste, affect_entire));
		break;
	}
	case bind::SaveLoadHold::None:
		break;
	}
}

bind::SaveLoadHold ClipControls::hold() const {
	if (const bind::ClipScreen* s = screen(); s != nullptr) {
		if (const bind::SaveLoadHold host = s->hold(); host != bind::SaveLoadHold::None) {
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

void ClipControls::end_hold() const {
	if (bind::ClipScreen* s = screen(); s != nullptr && s->hold() != bind::SaveLoadHold::None) {
		s->end_hold();
	}
	if (controls_ != nullptr) {
		controls_->end_load_save_hold();
	}
}

bool ClipControls::button(ButtonId b, bool on, const shell::UiContext& ctx, const bind::KeyboardClip& clip, bool idle) {
	bind::ClipScreen* const s = screen();
	// A record count-in and a stem export were modes of their own in `main`, so no "no mode" arm acts during either.
	const bool engine = bind::engine_mode_active(ports_);
	idle = idle && !engine;
	const bind::SaveLoadHold hold = this->hold();
	const bool midi = clip.kind == TrackKind::MIDI_OUT;

	// SAVE held: the next press says what to save, and ends the hold whatever it is.
	if (hold == bind::SaveLoadHold::Save && on) {
		end_hold();
		if (midi && is_mod_encoder(b)) {
			(void)s->open_midi_device_browser(true);
		}
		else if (b == ButtonId::XEnc) {
			open_pattern_browser(*s, hold, ctx, clip.affect_entire);
		}
		else if ((b == ButtonId::Synth || b == ButtonId::Kit || b == ButtonId::Midi) && b == button_of(clip.kind)) {
			(void)s->open_preset_save();
		}
		return true;
	}

	// LOAD held: only a load's own buttons end the hold.
	if (hold == bind::SaveLoadHold::Load && on) {
		if (midi && is_mod_encoder(b)) {
			end_hold();
			(void)s->open_midi_device_browser(false);
		}
		else if (b == ButtonId::XEnc) {
			end_hold();
			open_pattern_browser(*s, hold, ctx, clip.affect_entire);
		}
		else if (b == ButtonId::Synth || b == ButtonId::Kit || b == ButtonId::Midi) {
			end_hold();
			(void)s->open_preset_load(b == ButtonId::Synth ? TrackKind::SYNTH
			                          : b == ButtonId::Kit ? TrackKind::KIT
			                                               : TrackKind::MIDI_OUT);
		}
		return true;
	}

	switch (b) {
	case ButtonId::SelectEnc:
		if (ctx.shift) {
			return false;
		}
		if (on && idle && s != nullptr) {
			(void)s->open_menu();
		}
		return true;
	case ButtonId::AffectEntire:
		if (on && idle && clip.kind == TrackKind::KIT && edits() != nullptr) {
			edits()->set_affect_entire(clip.clip, !clip.affect_entire);
		}
		return true;
	case ButtonId::Back:
		// BACK with the horizontal encoder held clears the clip: that mode alone
		// (`InstrumentClipMinder::buttonAction`'s exact `UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON`), so not during a
		// count-in or an export.
		if (!ctx.held.has(ButtonId::XEnc) || engine) {
			return false;
		}
		if (on && s != nullptr) {
			show_clip_cleared(s->clear_clip());
		}
		return true;
	case ButtonId::Synth:
	case ButtonId::Kit:
	case ButtonId::Midi:
	case ButtonId::Cv:
		if (on && idle && edits() != nullptr) {
			(void)edits()->change_device(clip.clip, b == ButtonId::Synth  ? TrackKind::SYNTH
			                                        : b == ButtonId::Kit  ? TrackKind::KIT
			                                        : b == ButtonId::Midi ? TrackKind::MIDI_OUT
			                                                              : TrackKind::CV);
		}
		return true;
	default:
		return false;
	}
}

void ClipControls::select_turn(int8_t offset, const shell::UiContext& ctx) {
	bind::ClipScreen* const s = screen();
	if (s == nullptr) {
		return;
	}
	if (s->selecting_midi_cc()) {
		show_midi_cc(s->turn_midi_cc(offset, ctx.held.has(ButtonId::SelectEnc)));
	}
	else {
		s->navigate_presets(offset);
	}
}

void ClipControls::leds(widgets::core::LedFrame& frame, const bind::KeyboardClip& clip) const {
	(void)frame.set(led(ButtonId::Synth), clip.kind == TrackKind::SYNTH ? kOn : kOff);
	(void)frame.set(led(ButtonId::Kit), clip.kind == TrackKind::KIT ? kOn : kOff);
	(void)frame.set(led(ButtonId::Midi), clip.kind == TrackKind::MIDI_OUT ? kOn : kOff);
	(void)frame.set(led(ButtonId::Cv), clip.kind == TrackKind::CV ? kOn : kOff);
	const bind::ClipScreen* const s = screen();
	(void)frame.set(led(ButtonId::CrossScreen), s != nullptr && s->wrap_editing(clip.clip) ? kOn : kOff);
	(void)frame.set(led(ButtonId::Scale), clip.in_scale_mode && clip.kind != TrackKind::KIT ? kOn : kOff);
	(void)frame.set(led(ButtonId::Back), kOff);
	// A named MIDI or gate drum's flash, over the type LEDs above.
	if (ports_ != nullptr && ports_->note_session != nullptr) {
		ports_->note_session->drum_alert().leds(frame);
	}
}

} // namespace deluge::ui::scenes::services
