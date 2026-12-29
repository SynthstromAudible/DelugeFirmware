/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "modulation/params/param.h"
#include "host/chains/params.h"
#include "host/params/rows.h"
#include "model/song/song.h"
#include "plugin/types/param.h"
#include "util/misc.h"
import std.compat;
import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace deluge::modulation::params {

const plugin::ParamInfo* paramInfoFor(Kind kind, int32_t paramId) {
	if (paramId < 0) {
		return nullptr;
	}
	if (kind == Kind::Arp) {
		return static_cast<std::size_t>(paramId) < note_devices::arp::params::kParamCount
		           ? &note_devices::arp::params::kParams[paramId].info
				   : nullptr;
	}
	return deluge::host::params::param_row_at(kind, static_cast<uint32_t>(paramId));
}

bool hasParamFlag(Kind kind, int32_t paramId, plugin::ParamFlag flag) {
	const plugin::ParamInfo* info = paramInfoFor(kind, paramId);
	return info != nullptr && info->flags.has(flag);
}

bool isParamBipolar(Kind kind, int32_t paramID) {
	return deluge::host::params::is_bipolar_at(kind, static_cast<uint32_t>(paramID));
}

bool isParamArpRhythm(Kind kind, int32_t paramID) {
	return kind == Kind::Arp && paramID >= 0
	       && note_devices::arp::params::is_rhythm(note_devices::arp::params::id_at(static_cast<std::size_t>(paramID)));
}

bool isParamStutter(Kind kind, int32_t paramID) {
	return deluge::host::params::is_stutter_rate_at(kind, static_cast<uint32_t>(paramID));
}

bool isParamQuantizedStutter(Kind kind, int32_t paramID, const deluge::model::EffectsOwner* owner) {
	return isParamStutter(kind, paramID) && owner != nullptr
	       && (owner->effects().stutter.use_song_stutter
	               ? currentSong->live.master_channel.binding().effects().stutter.quantized
				   : owner->effects().stutter.quantized);
}

bool paramNeedsLPF(ParamType p, bool fromAutomation) {
	// Volumes and the like smooth a user's change so it doesn't step, but take a step of automation at once so the
	// step lands at its value
	return hasParamFlag(Kind::Patched, p, plugin::ParamFlag::Smoothed)
	       || (!fromAutomation && hasParamFlag(Kind::Patched, p, plugin::ParamFlag::SmoothedUserOnly));
}

/// @brief The name the instrument's or the global effectable's table gives id @p param, or "none".
constexpr char const* tableName(std::span<const plugin::ParamInfo> table, ParamType param) {
	const plugin::ParamInfo* row = plugin::find_param(table, plugin::ParamId{param});
	return row != nullptr ? row->file_name.data() : "none";
}

constexpr char const* paramNameForFileConst(Kind const kind, ParamType const param, bool forMidiFollowFile = false) {
	// Patched params have one name whichever collection asks, the runtime index's param's
	if (param < UNPATCHED_START) {
		return param < kNumParams
		           ? tableName(instruments::classic::params::kParams,
				               static_cast<ParamType>(instruments::classic::params::flat_param_id(param).value))
				   : "none";
	}
	if (kind == Kind::UnpatchedGlobal) {
		const auto unpatched = static_cast<UnpatchedGlobal>(param - UNPATCHED_START);
		if (forMidiFollowFile && unpatched == UNPATCHED_VOLUME) {
			return "volumePostFX"; // the old MIDIFollow.XML's vocabulary (deluge-upgrade converts it)
		}
		if (forMidiFollowFile && unpatched == UNPATCHED_PITCH_ADJUST) {
			return "pitch"; // the old MIDIFollow.XML's vocabulary (deluge-upgrade converts it)
		}
		if (unpatched == UNPATCHED_TEMPO) {
			// A learned knob or a MIDI follow mapping can't name the tempo; only the param block writes it, from the
			// codec's own table
			return "none";
		}
		return tableName(host::chains::kParams, param);
	}
	// A sound's own unpatched params only for a sound's collection; the shared ones for any
	if (kind == Kind::UnpatchedSound || param < UNPATCHED_START + UNPATCHED_NUM_SHARED) {
		return tableName(instruments::classic::params::kParams, param);
	}
	return "none";
}
char const* paramNameForFile(Kind const kind, ParamType const param, bool forMidiFollowFile) {
	return paramNameForFileConst(kind, param, forMidiFollowFile);
}
constexpr ParamType fileStringToParamConst(Kind kind, char const* name, bool allowPatched) {
	int32_t start = allowPatched ? 0 : UNPATCHED_START;
	for (int32_t p = start; p < kUnpatchedAndPatchedMaximum; ++p) {
		if (std::string_view(name) == paramNameForFileConst(kind, p)) {
			return p;
		}
	}

	if (std::string_view(name) == "range") {
		return util::to_underlying(PLACEHOLDER_RANGE); // For compatibility reading files from before V3.2.0
	}

	return util::to_underlying(GLOBAL_NONE);
}
ParamType fileStringToParam(Kind kind, char const* name, bool allowPatched) {
	return fileStringToParamConst(kind, name, allowPatched);
}
constexpr bool validateParams() {
	bool m = true;
	Kind kind = Kind::UnpatchedSound;
	for (int32_t p = 0; p < kUnpatchedAndPatchedMaximum; ++p) {
		auto name = paramNameForFileConst(kind, p);
		auto paramFromName = fileStringToParamConst(kind, name, true);
		if (p != paramFromName && std::string_view(name) != "none") {
			m = false;
		}
	}
	kind = Kind::UnpatchedGlobal;
	for (int32_t p = UNPATCHED_START; p < kUnpatchedAndPatchedMaximum; ++p) {
		auto name = paramNameForFileConst(kind, p);
		auto paramFromName = fileStringToParamConst(kind, name, false);
		if (p != paramFromName && std::string_view(name) != "none") {
			m = false;
		}
	}
	return m;
}
static_assert(validateParams());
} // namespace deluge::modulation::params
