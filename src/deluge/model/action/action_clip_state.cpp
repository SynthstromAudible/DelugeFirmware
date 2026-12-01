/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "model/action/action_clip_state.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"

ActionClipState::ActionClipState() {
}

ActionClipState::~ActionClipState() {
}

void ActionClipState::grabFromClip(Clip* thisClip) {
	// modKnobMode = thisClip->modKnobMode;

	if (thisClip->type == ClipType::INSTRUMENT) {
		InstrumentClip* instrumentClip = (InstrumentClip*)thisClip;
		yScrollSessionView[BEFORE] = instrumentClip->yScroll;
		affectEntire = instrumentClip->affectEntire;
		wrapEditing = instrumentClip->wrapEditing;
		wrapEditLevel = instrumentClip->wrapEditLevel;

		selected_drum.reset();
		if (thisClip->output->type == OutputType::KIT) {
			Kit* kit = (Kit*)thisClip->output;
			if (kit->selected_drum() != nullptr) {
				if (kit->getDrumIndex(kit->selected_drum()) == -1) {
					kit->select_drum(nullptr); // a selection the kit does not hold
				}
				else {
					selected_drum = kit->selected_drum()->id();
				}
			}
		}
	}
}
