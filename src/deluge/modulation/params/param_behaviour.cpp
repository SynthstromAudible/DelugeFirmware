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
#include "modulation/params/param_behaviour.h"

#include "definitions_cxx.hpp" // X_PITCH_BEND

#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include <cstdint>

namespace deluge::modulation::params {

namespace {

/// Whether a @p kind collection is an unpatched set: the one whose table flags decide its detent, undo and float
/// interpolation (a patched set's decide its detent only).
constexpr bool is_unpatched(Kind kind) {
	return kind == Kind::UnpatchedSound || kind == Kind::UnpatchedGlobal;
}

plugin::MappingKind mapping_of(Kind kind, int32_t id) {
	switch (kind) {
	case Kind::PatchCable:
		return plugin::MappingKind::CableDepth;
	case Kind::Midi:
		return plugin::MappingKind::Standard;
	case Kind::Expression:
		if (id != X_PITCH_BEND) {
			return plugin::MappingKind::Unipolar;
		}
		break;
	default:
		break;
	}
	const plugin::ParamInfo* info = paramInfoFor(kind, id);
	return info != nullptr ? info->mapping : plugin::MappingKind::Standard;
}

} // namespace

int32_t knob_pos_for(Kind kind, int32_t id, int32_t value) {
	return plugin::to_knob(mapping_of(kind, id), value);
}

int32_t value_for_knob(Kind kind, int32_t id, int32_t knob_pos) {
	return plugin::from_knob(mapping_of(kind, id), knob_pos);
}

bool indicates_middle(Kind kind, int32_t id) {
	if (kind == Kind::PatchCable) {
		return true;
	}
	return (kind == Kind::Patched || is_unpatched(kind)) && hasParamFlag(kind, id, plugin::ParamFlag::MiddleDetent);
}

bool records_unautomated_change(Kind kind, int32_t id) {
	return !(is_unpatched(kind) && hasParamFlag(kind, id, plugin::ParamFlag::NoUndo));
}

bool interpolates_with_float(Kind kind, int32_t id) {
	return is_unpatched(kind) && hasParamFlag(kind, id, plugin::ParamFlag::FloatInterpolation);
}

bool may_interpolate(Kind kind, int32_t /*id*/) {
	return kind != Kind::Expression;
}

bool detent_follows_stutter(Kind kind, int32_t id) {
	return is_unpatched(kind) && id == UNPATCHED_STUTTER_RATE;
}

} // namespace deluge::modulation::params
