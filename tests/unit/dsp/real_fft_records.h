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

#include "real_fft_workloads.h"

#include <array>
#include <cstdint>

/// @file
/// @brief The outputs of NE10's int32 real FFT, recorded on x86 and on ARM: one digest per (direction, size, input
/// set), and one per size for its factor and twiddle tables.
namespace real_fft_records {

using real_fft_workloads::Direction;
using real_fft_workloads::InputSet;

/// @brief One transform's recorded output digest.
struct Record {
	Direction direction;
	int32_t magnitude;
	InputSet set;
	uint64_t digest;
};

/// @brief One size's recorded table digest.
struct TwiddleRecord {
	int32_t magnitude;
	uint64_t digest;
};

/// @brief Forward m = 4..13, then inverse m = 3..13, each over every input set.
inline constexpr std::array<Record, 84> kRecords{{
    {Direction::Forward, 4, InputSet::Random, 0xf729ab3e8f64ff56ULL},
    {Direction::Forward, 4, InputSet::Impulses, 0x4f6a412f57407d58ULL},
    {Direction::Forward, 4, InputSet::FullScale, 0x0653af95e0f35eadULL},
    {Direction::Forward, 4, InputSet::RealCycles, 0x426e830d9995027eULL},
    {Direction::Forward, 5, InputSet::Random, 0xd63d02202c2564fbULL},
    {Direction::Forward, 5, InputSet::Impulses, 0x10cd764881585fbbULL},
    {Direction::Forward, 5, InputSet::FullScale, 0x1a29dd125027a16dULL},
    {Direction::Forward, 5, InputSet::RealCycles, 0xe211fa8800d4bc48ULL},
    {Direction::Forward, 6, InputSet::Random, 0x6853db2bc509f46bULL},
    {Direction::Forward, 6, InputSet::Impulses, 0xa60c81764ed88f14ULL},
    {Direction::Forward, 6, InputSet::FullScale, 0xea45472e6bbb22edULL},
    {Direction::Forward, 6, InputSet::RealCycles, 0xb5576fce5e518e1dULL},
    {Direction::Forward, 7, InputSet::Random, 0x0f57dcd502fcfe4eULL},
    {Direction::Forward, 7, InputSet::Impulses, 0x5a0c6688d9b142f3ULL},
    {Direction::Forward, 7, InputSet::FullScale, 0x8921e41653e395edULL},
    {Direction::Forward, 7, InputSet::RealCycles, 0xd3a99c841ca921d5ULL},
    {Direction::Forward, 8, InputSet::Random, 0xb2022133531a2e7aULL},
    {Direction::Forward, 8, InputSet::Impulses, 0x183acef21a4596feULL},
    {Direction::Forward, 8, InputSet::FullScale, 0x69b0b4099d90bbedULL},
    {Direction::Forward, 8, InputSet::RealCycles, 0x36b6f8ed815b1d2dULL},
    {Direction::Forward, 9, InputSet::Random, 0xe535e12fb2e3c855ULL},
    {Direction::Forward, 9, InputSet::Impulses, 0x88506fe3c69f3700ULL},
    {Direction::Forward, 9, InputSet::FullScale, 0x4adccccc7d0a07edULL},
    {Direction::Forward, 9, InputSet::RealCycles, 0xb9ca4adc3a8b666dULL},
    {Direction::Forward, 10, InputSet::Random, 0xb8b25fdfea72f8e5ULL},
    {Direction::Forward, 10, InputSet::Impulses, 0x040743095da6824cULL},
    {Direction::Forward, 10, InputSet::FullScale, 0x49d3c89b53589fedULL},
    {Direction::Forward, 10, InputSet::RealCycles, 0xa89f3de70b350350ULL},
    {Direction::Forward, 11, InputSet::Random, 0x5cd5e67755c1eac3ULL},
    {Direction::Forward, 11, InputSet::Impulses, 0x752cbc6d048b3006ULL},
    {Direction::Forward, 11, InputSet::FullScale, 0x8ffc39542a85cfedULL},
    {Direction::Forward, 11, InputSet::RealCycles, 0x9c012fa91896b81bULL},
    {Direction::Forward, 12, InputSet::Random, 0x290d79444adb1b12ULL},
    {Direction::Forward, 12, InputSet::Impulses, 0xeded6c4f84fc7f86ULL},
    {Direction::Forward, 12, InputSet::FullScale, 0xfaac26e455202fedULL},
    {Direction::Forward, 12, InputSet::RealCycles, 0xf76e976773b6d3cbULL},
    {Direction::Forward, 13, InputSet::Random, 0x5a77074c62d7c4f7ULL},
    {Direction::Forward, 13, InputSet::Impulses, 0x95617e9a8d86c2a8ULL},
    {Direction::Forward, 13, InputSet::FullScale, 0xb7d01861c954efedULL},
    {Direction::Forward, 13, InputSet::RealCycles, 0x6518141cb5ac453eULL},
    {Direction::Inverse, 3, InputSet::Random, 0x7557c7e20431a3b9ULL},
    {Direction::Inverse, 3, InputSet::Impulses, 0xa421cd8a7972e985ULL},
    {Direction::Inverse, 3, InputSet::FullScale, 0x391522c8edc45a7dULL},
    {Direction::Inverse, 3, InputSet::RealCycles, 0xf035186eb390a8b5ULL},
    {Direction::Inverse, 4, InputSet::Random, 0xdf4d1cd1500b5f69ULL},
    {Direction::Inverse, 4, InputSet::Impulses, 0x2bde3c88f84a1899ULL},
    {Direction::Inverse, 4, InputSet::FullScale, 0x5506e19f2c820a15ULL},
    {Direction::Inverse, 4, InputSet::RealCycles, 0x04f27688fa324c05ULL},
    {Direction::Inverse, 5, InputSet::Random, 0xf0f3d7bbfd4c266dULL},
    {Direction::Inverse, 5, InputSet::Impulses, 0xe73f792d69973f09ULL},
    {Direction::Inverse, 5, InputSet::FullScale, 0x0ff8edfeb14b7f45ULL},
    {Direction::Inverse, 5, InputSet::RealCycles, 0x26f1f68ec825d7b5ULL},
    {Direction::Inverse, 6, InputSet::Random, 0xa53e7571aa454d49ULL},
    {Direction::Inverse, 6, InputSet::Impulses, 0xfe2231411611663dULL},
    {Direction::Inverse, 6, InputSet::FullScale, 0xdb665aa7b2c281e5ULL},
    {Direction::Inverse, 6, InputSet::RealCycles, 0xb4f8d5a98313db99ULL},
    {Direction::Inverse, 7, InputSet::Random, 0x7351650d6afad429ULL},
    {Direction::Inverse, 7, InputSet::Impulses, 0x5ceacb4cb81718fdULL},
    {Direction::Inverse, 7, InputSet::FullScale, 0xde9d3db52f6ba6a5ULL},
    {Direction::Inverse, 7, InputSet::RealCycles, 0x0423c7719b541b65ULL},
    {Direction::Inverse, 8, InputSet::Random, 0xc6b359383e37b875ULL},
    {Direction::Inverse, 8, InputSet::Impulses, 0x522820734172daddULL},
    {Direction::Inverse, 8, InputSet::FullScale, 0x53bb80e50b0b7025ULL},
    {Direction::Inverse, 8, InputSet::RealCycles, 0xf309127274b07721ULL},
    {Direction::Inverse, 9, InputSet::Random, 0x98343f52cd01f001ULL},
    {Direction::Inverse, 9, InputSet::Impulses, 0x73ece38adbb7eb15ULL},
    {Direction::Inverse, 9, InputSet::FullScale, 0xdf6ddc39c6910525ULL},
    {Direction::Inverse, 9, InputSet::RealCycles, 0x2337ae2184340349ULL},
    {Direction::Inverse, 10, InputSet::Random, 0x07da27af03951309ULL},
    {Direction::Inverse, 10, InputSet::Impulses, 0x9632f0d8cdd30de5ULL},
    {Direction::Inverse, 10, InputSet::FullScale, 0xbaf86c2582a42f25ULL},
    {Direction::Inverse, 10, InputSet::RealCycles, 0xf29b5101373cb2f9ULL},
    {Direction::Inverse, 11, InputSet::Random, 0x53c480a6051b5201ULL},
    {Direction::Inverse, 11, InputSet::Impulses, 0x1521d455da2ca295ULL},
    {Direction::Inverse, 11, InputSet::FullScale, 0x56bbdd720dea7b25ULL},
    {Direction::Inverse, 11, InputSet::RealCycles, 0x9053bc29590be1bdULL},
    {Direction::Inverse, 12, InputSet::Random, 0x647972c8f37971ddULL},
    {Direction::Inverse, 12, InputSet::Impulses, 0x9d6100bee8a4b3e1ULL},
    {Direction::Inverse, 12, InputSet::FullScale, 0xc3acc73db1f71325ULL},
    {Direction::Inverse, 12, InputSet::RealCycles, 0xf0614bda9a7fec7dULL},
    {Direction::Inverse, 13, InputSet::Random, 0x9f62294bdc0b34d5ULL},
    {Direction::Inverse, 13, InputSet::Impulses, 0x2005b2200d2b16b1ULL},
    {Direction::Inverse, 13, InputSet::FullScale, 0xdb6e9f0f30104325ULL},
    {Direction::Inverse, 13, InputSet::RealCycles, 0xfb156f3dc8cda2b9ULL},
}};

/// @brief m = 3..13.
inline constexpr std::array<TwiddleRecord, 11> kTwiddleRecords{{
    {3, 0xdf21c92641c73e0bULL},
    {4, 0xd48b3ffab3194266ULL},
    {5, 0x70970ef715d28b4eULL},
    {6, 0xb311026b4a648d1aULL},
    {7, 0x5863d51b60c7529aULL},
    {8, 0xa88a3825175a4f86ULL},
    {9, 0x9d7d6afa8b40180dULL},
    {10, 0xbfd610b2cd0ef4fcULL},
    {11, 0x6c3545f9803913f6ULL},
    {12, 0x02b9a90ff6b3606dULL},
    {13, 0x620e24f7ac5409b2ULL},
}};

} // namespace real_fft_records
