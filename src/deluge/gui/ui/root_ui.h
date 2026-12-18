/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#pragma once

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
import std.compat;
class Output;
class NoteRow;
class InstrumentClip;
class Clip;
class Sample;

class RootUI : public UI {
public:
	RootUI() = default;
	virtual bool getAffectEntire();
	RootUI* toRootUI() final { return this; }
	bool canSeeViewUnderneath() final { return true; }
	[[nodiscard]] virtual bool supportsTriplets() const { return true; }
	virtual void notifyPlaybackBegun() {}
	virtual uint32_t getGreyedOutRowsNotRepresentingOutput(Output* output) { return 0; }
	virtual void noteRowChanged(InstrumentClip* clip, NoteRow* noteRow) {}
	virtual void playbackEnded() {}
	virtual void clipNeedsReRendering(Clip* clip) {}

	/// @brief A pad a window over this view hands it, as the song menu's mode windows hand the song view theirs.
	/// @return The view's answer; `padAction`'s by default.
	virtual ActionResult padPassedBeneath(int32_t x, int32_t y, int32_t velocity) { return padAction(x, y, velocity); }
	/// @brief A horizontal (@p horizontal) or vertical turn a window over this view hands it.
	/// @return The view's answer; the encoder action's by default.
	virtual ActionResult scrollPassedBeneath(bool horizontal, int32_t offset) {
		return horizontal ? horizontalEncoderAction(offset) : verticalEncoderAction(offset);
	}
	virtual void sampleNeedsReRendering(Sample* sample) {}
	virtual void midiLearnFlash() {}
};
