#pragma once
/// @file
/// @brief `ClipControls`: the buttons an instrument clip screen hands its clip's own minder (legacy's
///        `InstrumentClipMinder::buttonAction`, `selectEncoderAction`, `setLedStates` and `renderOLED`), as scene code
///        the keyboard consults now and the instrument clip scene will.
///
/// It decides which arm a press takes, from the press, what is held and the clip, and runs the arm through the ports:
/// the instrument buttons and AFFECT ENTIRE through `bind::ClipEdits`; the SAVE- and LOAD-held browsers, the menu,
/// clearing the clip, stepping presets and a MIDI CC's choice through `bind::ClipScreen`, whose host runs the arm's
/// body as legacy's minder runs it.

#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"

import std.compat;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::services {

class GlobalControls;

/// @brief The horizontal encoder's push while SAVE or LOAD is held (@p hold): the clip's pattern browser on @p screen,
///        saving, or loading as CROSS SCREEN (no overwrite) or SCALE (no scaling) held in @p ctx says. The caller ends
///        the hold. Nothing for no hold. @p affect_entire is the kit's affect-entire, which saves or loads the whole
///        kit's pattern rather than the selected drum's; a kit with neither says so.
void open_pattern_browser(bind::ClipScreen& screen, bind::SaveLoadHold hold, const shell::UiContext& ctx,
                          bool affect_entire);

class ClipControls {
public:
	void set_ports(const bind::Ports* ports) { ports_ = ports; }

	/// @brief The global controls whose SAVE or LOAD hold the minder's arms read and end, for a scene that owns the
	///        hold itself; without them the hold is the host screen's.
	void set_controls(GlobalControls* controls) { controls_ = controls; }

	/// @brief A button the clip screen did not take. @p idle is legacy's
	///        `currentUIMode == UI_MODE_NONE` (`origin/main:src/deluge/gui/ui/ui.h`) as the screen knows it (no note
	/// auditioned, no hold of its own).
	/// @return Whether one of the minder's arms took it.
	bool button(shell::ButtonId b, bool on, const shell::UiContext& ctx, const bind::KeyboardClip& clip, bool idle);

	/// @brief A select turn the clip screen did not take: a MIDI CC's choice while one is being chosen, otherwise the
	///        next or previous preset.
	void select_turn(int8_t offset, const shell::UiContext& ctx);

	/// @brief The minder's LEDs: the clip's kind, CROSS SCREEN for wrapping edits, SCALE for scale mode, BACK off.
	void leds(widgets::core::LedFrame& frame, const bind::KeyboardClip& clip) const;

private:
	const bind::Ports* ports_ = nullptr;
	GlobalControls* controls_ = nullptr;
	[[nodiscard]] bind::SaveLoadHold hold() const;
	void end_hold() const;
	[[nodiscard]] bind::ClipScreen* screen() const { return ports_ != nullptr ? ports_->clip_screen : nullptr; }
	[[nodiscard]] bind::ClipEdits* edits() const { return ports_ != nullptr ? ports_->clip_edits : nullptr; }
};

} // namespace deluge::ui::scenes::services
