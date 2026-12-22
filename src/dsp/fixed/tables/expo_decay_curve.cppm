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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/// @file
/// @brief MI's FM drum envelope curve, the level after each 256th of the decay.
export module deluge.dsp.fixed.tables:expo_decay_curve;

import std.compat;

export namespace deluge::dsp::fixed::tables {

/// @brief 65535 − MI's lut_env_expo: entry i is the level after i/256 of the decay, UQ16 (65535 is 1.0), 257
/// entries with the endpoint. MI generated it (resources/lookup_tables.py) as
/// 65535 · (1 − e^(−4x)) / (1 − e^(−4 · 255/256)) at x = i/256, with its last entry repeating the one before, so the
/// level reaches 0 a 256th early and holds; here it is turned over into the level that remains. 16-byte aligned.
alignas(16) inline constexpr std::array<uint16_t, 257> kExpoDecayCurve{
    65535, 64500, 63481, 62478, 61490, 60517, 59560, 58617, 57689, 56775, 55876, 54990, 54119, 53260, 52415, 51583,
    50764, 49958, 49164, 48383, 47614, 46856, 46110, 45376, 44654, 43942, 43241, 42552, 41873, 41204, 40546, 39898,
    39261, 38633, 38015, 37406, 36807, 36217, 35636, 35064, 34501, 33947, 33402, 32865, 32336, 31815, 31303, 30798,
    30302, 29813, 29331, 28857, 28390, 27931, 27479, 27033, 26595, 26164, 25739, 25320, 24909, 24503, 24104, 23711,
    23324, 22943, 22568, 22199, 21836, 21478, 21126, 20779, 20438, 20101, 19771, 19445, 19124, 18808, 18498, 18191,
    17890, 17594, 17302, 17014, 16731, 16452, 16178, 15908, 15642, 15380, 15123, 14869, 14619, 14373, 14131, 13893,
    13658, 13427, 13200, 12976, 12755, 12538, 12325, 12114, 11907, 11704, 11503, 11305, 11111, 10919, 10731, 10545,
    10362, 10182, 10005, 9831,  9659,  9490,  9324,  9160,  8999,  8840,  8684,  8530,  8378,  8229,  8082,  7938,
    7795,  7655,  7517,  7382,  7248,  7116,  6987,  6859,  6734,  6610,  6488,  6368,  6250,  6134,  6020,  5907,
    5796,  5687,  5580,  5474,  5370,  5268,  5167,  5067,  4969,  4873,  4778,  4685,  4593,  4503,  4414,  4326,
    4240,  4155,  4071,  3989,  3907,  3828,  3749,  3672,  3596,  3521,  3447,  3374,  3302,  3232,  3163,  3094,
    3027,  2961,  2896,  2832,  2768,  2706,  2645,  2585,  2525,  2467,  2410,  2353,  2297,  2242,  2188,  2135,
    2083,  2031,  1981,  1931,  1881,  1833,  1785,  1738,  1692,  1647,  1602,  1558,  1514,  1472,  1430,  1388,
    1347,  1307,  1268,  1229,  1191,  1153,  1116,  1079,  1043,  1008,  973,   939,   905,   871,   839,   806,
    775,   743,   713,   682,   652,   623,   594,   566,   538,   510,   483,   456,   430,   404,   378,   353,
    329,   304,   280,   257,   233,   211,   188,   166,   144,   123,   101,   81,    60,    40,    20,    0,
    0,
};

} // namespace deluge::dsp::fixed::tables
