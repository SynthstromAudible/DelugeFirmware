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
/// @brief reSIDfp (libresidfp, Leandro Nini's successor to reSID) rendering a whole chip, as resid_bench.cpp does
/// reSID 0.16, and what it costs to set up.

#include "residfp_bench.h"

#include "SID.h"
#include <algorithm>
#include <cstdint>
#include <malloc.h>

namespace sid_bench {
namespace {

constexpr double kPalClock = 985248.0;

uint16_t sid_freq(float hz) {
	return static_cast<uint16_t>(std::min(65535.0, hz * 16777216.0 / kPalClock + 0.5));
}

constexpr uint8_t kGate = 0x01;
constexpr uint8_t kTriangle = 0x10;
constexpr uint8_t kSaw = 0x20;
constexpr uint8_t kPulse = 0x40;

void write_voice(reSIDfp::SID& sid, int voice, uint16_t freq, uint8_t control) {
	const int base = 7 * voice;
	sid.write(base + 0, freq & 0xFF);
	sid.write(base + 1, freq >> 8);
	sid.write(base + 2, 0x00); // pulse width 50%
	sid.write(base + 3, 0x08);
	sid.write(base + 5, 0x00); // fastest attack and decay
	sid.write(base + 6, 0xF0); // full sustain, fastest release
	sid.write(base + 4, control);
}

reSIDfp::SID* make(bool mos8580, FpSampling sampling) {
	auto* sid = new reSIDfp::SID;
	sid->setChipModel(mos8580 ? reSIDfp::CSG8580 : reSIDfp::MOS6581);
	sid->setSamplingParameters(kPalClock, sampling == FpSampling::RESAMPLE ? reSIDfp::RESAMPLE : reSIDfp::DECIMATE,
	                           kSampleRate);
	return sid;
}

} // namespace

Run render_fp_chip(const FpChipJob& job, float hz) {
	reSIDfp::SID* sid = make(job.mos8580, job.sampling);
	write_voice(*sid, 0, sid_freq(hz), kSaw | kGate);
	if (job.voices >= 2) {
		write_voice(*sid, 1, sid_freq(hz * 1.5f), kPulse | kGate);
	}
	if (job.voices >= 3) {
		write_voice(*sid, 2, sid_freq(hz * 2.f), kTriangle | kGate);
	}
	sid->write(0x15, 0x00);                                            // cutoff, low bits
	sid->write(0x16, 0x40);                                            // cutoff, high bits: FC 512, as resid_bench.cpp
	sid->write(0x17, 0x80 | (job.filter ? (1 << job.voices) - 1 : 0)); // resonance, and the voices it filters
	sid->write(0x18, 0x1F);                                            // low pass, full volume

	alignas(8) static int16_t block[kBlock];
	auto* audio = new int16_t[kTimedSamples];
	sid->clock(block, kBlock); // note-on block, untimed
	uint32_t instructions = 0;
	for (int b = 0; b < kTimedBlocks; b++) {
		const uint32_t start = counter();
		sid->clock(block, kBlock);
		instructions += counter() - start;
		std::copy_n(block, kBlock, audio + b * kBlock);
	}
	delete sid;
	return {.instructions = instructions, .audio = audio};
}

FpSetup fp_setup() {
	FpSetup setup{};
	const int before = mallinfo().uordblks;
	const uint32_t start = counter();
	reSIDfp::SID* first = make(false, FpSampling::RESAMPLE);
	setup.first_instructions = counter() - start;
	setup.first_heap_bytes = mallinfo().uordblks - before;
	const int between = mallinfo().uordblks;
	reSIDfp::SID* second = make(false, FpSampling::RESAMPLE);
	setup.each_heap_bytes = mallinfo().uordblks - between;
	delete second;
	delete first;
	setup.sid_object_bytes = sizeof(reSIDfp::SID);
	return setup;
}

} // namespace sid_bench
