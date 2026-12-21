/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief The keyboard view's instance, the half of its focus the scene cannot take, and the calls the code outside
///        the view makes.

#include "gui/views/keyboard_root.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_root_view.h"
#include "ui/scenes/keyboard/keyboard_scene.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/led/pad_leds.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "ui/views/grid/note_keyboard.h"
import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace {

using deluge::ui::scenes::keyboard::keyboard_scene;

/// @brief `InstrumentClipMinder::focusRegained`'s statements on the shared legacy state: the shared `View` takes its
///        focus with the knobs on the clip, and a MIDI-transpose clip leaves scale mode. The KEYBOARD and minder LEDs,
///        and the layout made valid for the clip, are the scene's.
void keyboardFocusRegained() {
	deluge::gui::shell_host::focus_knobs_on(getCurrentInstrumentClip());
	// A running stem export held the UI mode in `main`, which this exit waits out.
	if (!stemExport.running()) {
		MIDITranspose::exitScaleModeForMIDITransposeClips();
	}
}

/// @brief The keyboard redrawn, if it is the root.
void redraw_if_root() {
	if (getRootUI() != &keyboardScreen) {
		return;
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

/// @brief @p change run on the scene, and the scene redrawn, if the keyboard is the root.
template <typename F>
void on_root(F change) {
	if (getRootUI() != &keyboardScreen) {
		return;
	}
	change(keyboard_scene());
	redraw_if_root();
}

} // namespace

void KeyboardRootHooks::focus_regained() {
	keyboardFocusRegained();
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::keyboard::KeyboardScene>);

bool keyboard_follow_current_clip() {
	return keyboardScreen.followCurrentClip();
}

PLACE_SDRAM_BSS deluge::gui::ui::ShellRootView<deluge::ui::scenes::keyboard::KeyboardScene,
                                               deluge::gui::ui::NoLegacyMembers, KeyboardRootHooks>
    keyboardScreen{&keyboard_scene, deluge::ui::scenes::keyboard::kKeyboardSceneKind,
	               deluge::gui::ui::RootViewTraits{.type = UIType::KEYBOARD_SCREEN,
	                                               .knobs = UIModControllableContext::CLIP,
	                                               .clip_minder = true,
	                                               .triplets = true}};

void keyboardExitAuditionMode() {
	on_root([](auto& scene) { scene.exit_audition(); });
}

void keyboardScaleChanged() {
	on_root([](auto& scene) { scene.scale_changed(); });
}

void keyboardLayoutRefresh() {
	// `main` picks a layout the clip's kind can show from the keyboard's own KIT button (`selectLayout(0)`); from the
	// clip view the keyboard picks it when it next opens (`focusRegained`), which is where its popup shows.
	on_root([](auto& scene) { scene.refresh_layout(); });
}

void keyboardInstrumentChanged(Instrument* instrument) {
	if (instrument == nullptr) {
		return;
	}
	const bool synth = instrument->type == OutputType::SYNTH;
	const bool dx = synth && static_cast<SoundInstrument*>(instrument)->getSynthMode() == SynthMode::Dx7;
	// The current clip's columns, whichever view is the root, as legacy's `checkNewInstrument` ran.
	keyboard_scene().instrument_changed(synth, dx);
	redraw_if_root();
}

void keyboardTransitionPads(Color image[][kDisplayWidth + kSideBarWidth],
                            uint8_t occupancy[][kDisplayWidth + kSideBarWidth], bool sidebar) {
	const deluge::ui::views::grid::NoteKeyboardPads pads = keyboard_scene().transition_pads();
	const int32_t columns = sidebar ? kDisplayWidth + kSideBarWidth : kDisplayWidth;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		for (int32_t x = 0; x < columns; ++x) {
			image[y][x] = pads.colour[x][y];
		}
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			occupancy[y][x] = 64;
		}
		if (sidebar) {
			PadLEDs::refreshSidebarOccupancy(image[y], occupancy[y]);
		}
	}
}

void keyboardOpenedInBackground() {
	// Swapped in as the root under a UI open over it: the scene goes to the shell's root, beneath that UI.
	if (getRootUI() == &keyboardScreen) {
		keyboardScreen.openedInBackground();
	}
}
