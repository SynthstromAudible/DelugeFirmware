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
/// @brief reSID (Dag Lem's SID emulation, 0.16) rendered two ways: a whole chip, and only one Deluge voice's parts.
///
/// Built with -Dprotected=public (run.sh), for this file and reSID's own, so the parts render can reach a Voice's
/// oscillator and envelope and clock them itself. Nothing else is built that way.

#include "resid_bench.h"

#include "sid.h"
#include <algorithm>
#include <cstdint>
#include <malloc.h>

namespace sid_bench {
namespace {

constexpr double kPalClock = 985248.0;

/// The SID frequency register for @p hz: Fout = Fn * Fclk / 2^24
reg16 sid_freq(float hz) {
	return static_cast<reg16>(std::min(65535.0, hz * 16777216.0 / kPalClock + 0.5));
}

sampling_method resid_sampling(Sampling sampling) {
	switch (sampling) {
	case Sampling::FAST:
		return SAMPLE_FAST;
	case Sampling::INTERPOLATE:
		return SAMPLE_INTERPOLATE;
	case Sampling::RESAMPLE_INTERPOLATE:
		return SAMPLE_RESAMPLE_INTERPOLATE;
	case Sampling::RESAMPLE_FAST:
		return SAMPLE_RESAMPLE_FAST;
	}
	return SAMPLE_FAST;
}

constexpr reg8 kGate = 0x01;
constexpr reg8 kSync = 0x02;
constexpr reg8 kTriangle = 0x10;
constexpr reg8 kSaw = 0x20;
constexpr reg8 kPulse = 0x40;
constexpr reg8 kAttackDecay = 0x00;        ///< Fastest attack and decay
constexpr reg8 kSustainRelease = 0xF0;     ///< Full sustain, fastest release
constexpr reg8 kSlowAttackDecay = 0x09;    ///< Fastest attack, decay 750 ms
constexpr reg8 kSlowSustainRelease = 0xF9; ///< Full sustain, release 750 ms

void write_voice(SID& sid, int voice, reg16 freq, reg8 control) {
	const reg8 base = 7 * voice;
	sid.write(base + 0, freq & 0xFF);
	sid.write(base + 1, freq >> 8);
	sid.write(base + 2, 0x00); // pulse width 50%
	sid.write(base + 3, 0x08);
	sid.write(base + 5, kAttackDecay);
	sid.write(base + 6, kSustainRelease);
	sid.write(base + 4, control);
}

int16_t clamp16(int value) {
	return static_cast<int16_t>(std::clamp(value, -32768, 32767));
}

} // namespace

Run render_chip(const ChipJob& job, float hz) {
	auto* sid = new SID;
	sid->set_chip_model(MOS6581);
	sid->set_sampling_parameters(kPalClock, resid_sampling(job.sampling), kSampleRate);
	sid->enable_filter(job.filter);

	// Voice 1 is synced to voice 3 (the chip's wiring): the master sets the pitch heard, the synced voice's own pitch
	// the timbre, as the VA engine's sync
	write_voice(*sid, 0, sid_freq(job.sync ? hz * 2.3f : hz), kSaw | kGate | (job.sync ? kSync : 0));
	if (job.voices >= 2) {
		write_voice(*sid, 1, sid_freq(hz * 1.5f), kPulse | kGate);
	}
	if (job.voices >= 3 || job.sync) {
		write_voice(*sid, 2, sid_freq(hz * (job.sync ? 1.f : 2.f)), job.voices >= 3 ? (kTriangle | kGate) : kTriangle);
	}
	sid->write(0x15, 0x00); // cutoff, low bits
	sid->write(0x16, 0x40); // cutoff, high bits: about a quarter of the way up
	sid->write(0x17, 0x80 | (job.filter ? (1 << job.voices) - 1 : 0)); // resonance, and the voices it filters
	sid->write(0x18, 0x1F);                                            // low pass, full volume

	alignas(8) static short block[kBlock];
	auto* audio = new int16_t[kTimedSamples];
	cycle_count owed = 1 << 30;      // more than any block wants: clock() returns once it has n samples
	sid->clock(owed, block, kBlock); // note-on block, untimed

	uint32_t instructions = 0;
	for (int b = 0; b < kTimedBlocks; b++) {
		owed = 1 << 30;
		const uint32_t start = counter();
		sid->clock(owed, block, kBlock);
		instructions += counter() - start;
		std::copy_n(block, kBlock, audio + b * kBlock);
	}
	delete sid;
	return {.instructions = instructions, .audio = audio};
}

Run render_parts(const PartsJob& job, float hz) {
	// A heard voice, and the master it's synced to if there is one
	auto* voice = new Voice;
	auto* master = new Voice;
	auto* filter = new Filter;
	voice->set_chip_model(MOS6581);
	master->set_chip_model(MOS6581);
	filter->set_chip_model(MOS6581);
	voice->set_sync_source(master);
	master->set_sync_source(voice);

	const reg16 freq = sid_freq(job.sync ? hz * 2.3f : hz);
	voice->wave.writeFREQ_LO(freq & 0xFF);
	voice->wave.writeFREQ_HI(freq >> 8);
	voice->envelope.writeATTACK_DECAY(job.slow_envelope ? kSlowAttackDecay : kAttackDecay);
	voice->envelope.writeSUSTAIN_RELEASE(job.slow_envelope ? kSlowSustainRelease : kSustainRelease);
	voice->writeCONTROL_REG(kSaw | kGate | (job.sync ? kSync : 0));
	if (job.sync) {
		const reg16 master_freq = sid_freq(hz);
		master->wave.writeFREQ_LO(master_freq & 0xFF);
		master->wave.writeFREQ_HI(master_freq >> 8);
		master->writeCONTROL_REG(kTriangle);
	}
	filter->enable_filter(true);
	filter->writeFC_LO(0x00);
	filter->writeFC_HI(0x40);
	filter->writeRES_FILT(0x81); // resonance, voice 1 filtered
	filter->writeMODE_VOL(0x1F);

	// Cycles per sample in 16.16, as SID::clock_fast() keeps them
	const auto cycles_per_sample = static_cast<cycle_count>(kPalClock / kSampleRate * 65536.0 + 0.5);
	cycle_count sample_offset = 0;

	auto* audio = new int16_t[kTimedSamples];
	uint32_t instructions = 0;
	for (int b = -1; b < kTimedBlocks; b++) { // block -1: note-on, untimed
		alignas(8) int16_t block[kBlock];
		const uint32_t start = counter();
		for (int i = 0; i < kBlock; i++) {
			const cycle_count next = sample_offset + cycles_per_sample + (1 << 15);
			cycle_count delta_t = next >> 16;
			sample_offset = (next & 0xFFFF) - (1 << 15);

			voice->envelope.clock(delta_t);
			if (job.sync) {
				// Step to each master MSB toggle, as SID::clock(delta_t) does, so the sync lands on its cycle
				while (delta_t) {
					cycle_count step = delta_t;
					const WaveformGenerator& wave = master->wave;
					if (wave.freq) {
						const reg24 to_toggle = (wave.accumulator & 0x800000 ? 0x1000000 : 0x800000) - wave.accumulator;
						step = std::min<cycle_count>(step, (to_toggle + wave.freq - 1) / wave.freq);
					}
					master->wave.clock(step);
					voice->wave.clock(step);
					voice->wave.synchronize();
					delta_t -= step;
				}
			}
			else {
				voice->wave.clock(delta_t);
			}

			if (job.filter) {
				filter->clock(next >> 16, voice->output(), 0, 0, 0);
				block[i] = clamp16(filter->output() / 11);
			}
			else {
				// Less the 6581's DC, [-2048*255, 2047*255]: shifted, about 16 bits
				block[i] = clamp16((voice->output() - voice->voice_DC) >> 5);
			}
		}
		const uint32_t end = counter();
		if (b >= 0) {
			instructions += end - start;
			std::copy_n(block, kBlock, audio + b * kBlock);
		}
	}
	delete filter;
	delete master;
	delete voice;
	return {.instructions = instructions, .audio = audio};
}

int chip_heap_bytes(Sampling sampling) {
	const int before = mallinfo().uordblks;
	auto* sid = new SID;
	sid->set_sampling_parameters(kPalClock, resid_sampling(sampling), kSampleRate);
	const int bytes = mallinfo().uordblks - before;
	delete sid;
	return bytes;
}

int sid_object_bytes() {
	return sizeof(SID);
}

int parts_object_bytes(bool filter, bool sync) {
	return sizeof(Voice) * (sync ? 2 : 1) + (filter ? sizeof(Filter) : 0);
}

} // namespace sid_bench
