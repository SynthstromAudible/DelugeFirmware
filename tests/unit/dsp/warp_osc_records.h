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

// warp_osc_spec's pinned digests: W0's fp::warp::Osc outputs, recorded 2026-11-29 before its coefficients and state
// split into OscBlockT / OscStateT. A change here is a change in what the oscillator renders.

#include <array>
#include <cstdint>

namespace warp_records {

struct Record {
	const char* name;
	uint32_t digest;
};

inline constexpr std::array kOscDigests{
    Record{"mode1_x1", 0xc3e8f20bU},        Record{"mode1_x2", 0xb4c60986U},
    Record{"mode2_x1", 0xcb868055U},        Record{"mode2_x2", 0xe89ef597U},
    Record{"mode3_x1", 0x45486071U},        Record{"mode3_x2", 0xf31103c7U},
    Record{"mode4_x1", 0x74480b08U},        Record{"mode4_x2", 0xf30ef6f6U},
    Record{"mode5_x1", 0x5a0286e6U},        Record{"mode5_x2", 0xe1e2c0cbU},
    Record{"mode6_x1", 0x630845b1U},        Record{"mode6_x2", 0x77329593U},
    Record{"mode7_x1", 0xf8887c36U},        Record{"mode7_x2", 0xb793f3ceU},
    Record{"mode8_x1", 0x3017c417U},        Record{"mode8_x2", 0xd6181f97U},
    Record{"mode9_x1", 0xda9f383cU},        Record{"mode9_x2", 0xbfed077bU},
    Record{"mode10_x1", 0x1249fdc5U},       Record{"mode10_x2", 0xb8af37c5U},
    Record{"mode11_x1", 0x44dd567eU},       Record{"mode11_x2", 0x6afd6cacU},
    Record{"pm_then_squeeze", 0x9e5e9ef7U}, Record{"squeeze_then_pm", 0xd9f8fc53U},
    Record{"fold_then_drive", 0x975d226aU}, Record{"feedback", 0x68e7abc1U},
    Record{"shape0", 0xefef4d83U},          Record{"shape1", 0xc90709dfU},
    Record{"shape2", 0x34d3caa6U},          Record{"shape3", 0xe8bf2252U},
    Record{"decimated", 0x3e15c5d7U},
};

} // namespace warp_records
