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
/// @brief The float instrument cases' host stand-in: setup and blocks that do nothing.
/// @details The device cases (src/deluge/bench/float_instrument_cases.cpp) take their memory from the app's
/// allocator, which the host specs do not link. They check the list's names, lanes and line count through these; the
/// instrument itself is specced in tests/unit/instruments/modern, and the device run is where each block is timed.

#include "bench/cases.h"

#include <cstddef>

namespace deluge::bench {

// These cover the list, not the case's behaviour.

template <std::size_t kParts, bool kViaClap, InstrumentLoad kLoad>
void FloatInstrumentCase<kParts, kViaClap, kLoad>::setup(std::size_t /*n*/) {
}

template <std::size_t kParts, bool kViaClap, InstrumentLoad kLoad>
void FloatInstrumentCase<kParts, kViaClap, kLoad>::block(std::size_t /*n*/) {
}

template class FloatInstrumentCase<1, true>;
template class FloatInstrumentCase<4, true>;
template class FloatInstrumentCase<4, false>;
template class FloatInstrumentCase<4, false, InstrumentLoad::MATRIX>;
template class FloatInstrumentCase<4, false, InstrumentLoad::ENVELOPES>;
template class FloatInstrumentCase<4, false, InstrumentLoad::SVF_SLOT>;
template class FloatInstrumentCase<4, false, InstrumentLoad::SVF_FUSED>;
template class FloatInstrumentCase<4, false, InstrumentLoad::STRING_SLOT>;
template class FloatInstrumentCase<4, false, InstrumentLoad::MODAL_SLOT>;

} // namespace deluge::bench
