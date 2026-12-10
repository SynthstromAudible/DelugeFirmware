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

#include "model/consequence/consequence_mod_knob_cc.h"

#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"

Error ConsequenceModKnobCc::revert(TimeType time, ModelStack* modelStack) {
	Output* output = modelStack->song->outputForId(track_.output_id);
	if (output == nullptr || output->type != OutputType::MIDI_OUT || output->docOutput_ == nullptr) {
		return Error::NONE;
	}
	auto& midi = *static_cast<MIDIInstrument*>(output);
	if (knob_ >= midi.modKnobCCAssignments.size() || knob_ >= output->docOutput_->mod_knob_ccs.size()) {
		return Error::NONE;
	}
	const int8_t cc = time == BEFORE ? from_ : to_;
	midi.modKnobCCAssignments[knob_] = cc;
	output->docOutput_->mod_knob_ccs[knob_] = MIDIInstrument::modKnobCcOf(cc);
	return Error::NONE;
}
