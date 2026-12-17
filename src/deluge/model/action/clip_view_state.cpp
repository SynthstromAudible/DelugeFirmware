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
#include "model/action/clip_view_state.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include <optional>

std::optional<ClipViewState> ClipViewState::of(::Clip& clip) {
	if (clip.type != ClipType::INSTRUMENT) {
		return std::nullopt;
	}
	auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
	ClipViewState state{.affect_entire = instrument_clip.affectEntire,
	                    .wrap_editing = instrument_clip.wrapEditing,
	                    .wrap_edit_level = instrument_clip.wrapEditLevel};
	state.y_scroll[BEFORE] = instrument_clip.yScroll;
	if (clip.output->type == OutputType::KIT) {
		Kit* kit = static_cast<Kit*>(clip.output);
		if (kit->selected_drum() != nullptr) {
			if (!kit->holds(kit->selected_drum())) {
				kit->select_drum(nullptr); // a selection the kit does not hold
			}
			else {
				state.selected_drum = kit->selected_drum()->id();
			}
		}
	}
	return state;
}

bool ClipViewState::restore(::InstrumentClip& clip, TimeType time) const {
	clip.yScroll = y_scroll[time];
	clip.affectEntire = affect_entire;
	clip.wrapEditing = wrap_editing;
	clip.wrapEditLevel = wrap_edit_level;
	if (clip.output->type == OutputType::KIT) {
		Kit* kit = static_cast<Kit*>(clip.output);
		Drum* before = kit->selected_drum();
		kit->select_drum(selected_drum ? kit->drumWithId(*selected_drum) : nullptr);
		return !clip.affectEntire && before != kit->selected_drum();
	}
	return false;
}
