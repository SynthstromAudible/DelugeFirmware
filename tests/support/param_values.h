#pragma once

#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"

#include <cstdint>

/// Test setup: a lane's value written as the model's base, which every reader of a set no player plays takes, and as
/// its manager's cursor, which the engine still writes until P5-4a2c2b.
inline void setValueForTest(ParamSet& set, int32_t p, int32_t value) {
	set.params[p].setPlayed(value);
	set.docForParam(p)->current_value = value;
}

/// @copydoc setValueForTest(ParamSet&, int32_t, int32_t)
inline void setValueForTest(PatchCableSet& set, int32_t c, int32_t value) {
	set.patchCables[c].param.setPlayed(value);
	set.docForParam(c)->current_value = value;
}
