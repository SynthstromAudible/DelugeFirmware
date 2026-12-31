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

#pragma once

#include "model/output.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_value.h"

/// A copy of a parameter to save. Writing a file can run playback and MIDI input, which may change the parameter
/// between the writes of its value and of the clip value and relative data saved with it, so all of them are written
/// from one copy made first. Its clip value is detached from any baseline, so they're all written against one.
class AutoParamSnapshot {
public:
	AutoParamSnapshot() = default;
	AutoParamSnapshot(const AutoParamSnapshot&) = delete;
	AutoParamSnapshot& operator=(const AutoParamSnapshot&) = delete;
	AutoParamSnapshot(AutoParamSnapshot&&) = delete;
	AutoParamSnapshot& operator=(AutoParamSnapshot&&) = delete;
	~AutoParamSnapshot() {
		UnannouncedParameterChanges unannounced;
		param_.deleteAutomationBasicForSetup();
	}

	/// Copies live, whose clip value is clip, if it has one. Returns false if there wasn't memory to copy its curve.
	/// Nothing but the writer reads the copy, so neither taking nor freeing it announces a change: that would make
	/// every collection, e.g. those of the clips playing while the song saves, resolve its render values again.
	bool take(AutoParam& live, const ClipParamValue* clip) {
		UnannouncedParameterChanges unannounced;
		if (clip != nullptr) {
			clip_ = *clip;
			clip_.bindPreset(nullptr);
			param_.bindClipValue(&clip_);
		}
		param_.cloneFrom(&live, true);
		if (clip != nullptr) {
			// Against the baseline as a song's write began, which a held edit may have changed since. The curve's
			// offsets are from the clip value, so it moves with it, as it does with the baseline.
			int64_t value = Output::SongWrite::clipValueToSave(*clip);
			if (value != clip_.getUnclampedValue()) {
				clip_.setUnclampedValue(value);
			}
		}
		return param_.nodeCount() == live.nodeCount();
	}
	[[nodiscard]] AutoParam& param() { return param_; }
	[[nodiscard]] int32_t clipValue() const { return clip_.getValue(); }

private:
	ClipParamValue clip_;
	AutoParam param_;
};
