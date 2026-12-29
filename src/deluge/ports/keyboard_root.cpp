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
/// @brief See `keyboard_root.h`.

#include "ports/keyboard_root.h"
#include "definitions_cxx.hpp"
#include "model/instrument/instrument.h"
#include "ports/view.h"
#include "processing/sound/sound_instrument.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/root_kinds.h"

namespace deluge::ports {
namespace {

using deluge::ui::scenes::keyboard::keyboard_scene;
using deluge::ui::scenes::root_kind::kKeyboard;

/// @brief @p change run on the scene, and its grid drawn again, if the keyboard is the root.
template <typename F>
void on_root(F change) {
	if (!view::root_is(kKeyboard)) {
		return;
	}
	change(keyboard_scene());
	view::redraw_if_root(kKeyboard);
}

} // namespace

void keyboard_exit_audition() {
	on_root([](auto& scene) { scene.exit_audition(); });
}

void keyboard_scale_changed() {
	on_root([](auto& scene) { scene.scale_changed(); });
}

void keyboard_refresh_layout() {
	on_root([](auto& scene) { scene.refresh_layout(); });
}

void keyboard_instrument_changed(Instrument* instrument) {
	if (instrument == nullptr) {
		return;
	}
	const bool synth = instrument->type == OutputType::SYNTH;
	const bool dx = synth && static_cast<SoundInstrument*>(instrument)->getSynthMode() == SynthMode::Dx7;
	keyboard_scene().instrument_changed(synth, dx);
	view::redraw_if_root(kKeyboard);
}

} // namespace deluge::ports
