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
/// @brief The SID benchmark's driver: every render at a low and a high note, as instructions per sample and against the
/// complex synth mode's saw, plus each render's audio as a .wav (written to the host through semihosting).

#include "bench_common.h"
#include "resid_bench.h"
#include "residfp_bench.h"
#include "sid_engine_bench.h"
#include "va_bench.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>

/// The heap: the semihosting startup's own one is unusable under QEMU (newlib's first allocation fails), so the
/// C library's sbrk takes from here. Big enough for SAMPLE_RESAMPLE_FAST's table (about 13 MB) and reSIDfp's tables
alignas(16) static unsigned char arena[96 << 20];
static size_t arena_used = 0;

extern "C" void* _sbrk(ptrdiff_t bytes) {
	if (arena_used + bytes > sizeof(arena)) {
		errno = ENOMEM;
		return reinterpret_cast<void*>(-1);
	}
	void* start = arena + arena_used;
	arena_used += bytes;
	return start;
}

/// Entropy, which reSIDfp's background noise seeds itself from (std::random_device): bare metal has none, so a fixed
/// pattern. The noise is only its faint hiss; nothing measured depends on it
extern "C" int _getentropy(void* buffer, size_t length) {
	auto* bytes = static_cast<unsigned char*>(buffer);
	for (size_t i = 0; i < length; i++) {
		bytes[i] = static_cast<unsigned char>((i * 151u) + 17u);
	}
	return 0;
}

namespace {

using namespace sid_bench;

void put_le(std::FILE* file, uint32_t value, int bytes) {
	for (int i = 0; i < bytes; i++) {
		std::fputc((value >> (8 * i)) & 0xFF, file);
	}
}

/// @p samples, mono 16 bit at kSampleRate, to @p path on the host
void write_wav(const char* path, const int16_t* samples, int count) {
	std::FILE* file = std::fopen(path, "wb");
	if (file == nullptr) {
		std::printf("  (couldn't write %s)\n", path);
		return;
	}
	const uint32_t data = count * 2;
	std::fputs("RIFF", file);
	put_le(file, 36 + data, 4);
	std::fputs("WAVEfmt ", file);
	put_le(file, 16, 4);
	put_le(file, 1, 2); // PCM
	put_le(file, 1, 2); // mono
	put_le(file, kSampleRate, 4);
	put_le(file, kSampleRate * 2, 4);
	put_le(file, 2, 2);
	put_le(file, 16, 2);
	std::fputs("data", file);
	put_le(file, data, 4);
	std::fwrite(samples, 2, count, file);
	std::fclose(file);
}

/// The VA saw's cost at each pitch, what the others are compared with
uint32_t reference[2];

void report(const char* name, int pitch, float hz, const Run& run) {
	if (reference[pitch] == 0) {
		reference[pitch] = run.instructions;
	}
	// Peak level, a check that something played
	int peak = 0;
	for (int i = 0; i < kTimedSamples; i++) {
		const int magnitude = run.audio[i] < 0 ? -run.audio[i] : run.audio[i];
		peak = magnitude > peak ? magnitude : peak;
	}
	const uint32_t whole = run.instructions / kTimedSamples;
	const uint32_t tenths = (run.instructions * 10ull / kTimedSamples) % 10;
	const uint32_t ratio_hundredths = run.instructions * 100ull / reference[pitch];
	std::printf("%-28s %5d Hz %7lu.%lu %6lu.%02lu x %6d\n", name, static_cast<int>(hz),
	            static_cast<unsigned long>(whole), static_cast<unsigned long>(tenths),
	            static_cast<unsigned long>(ratio_hundredths / 100), static_cast<unsigned long>(ratio_hundredths % 100),
	            peak);
	char path[96];
	std::snprintf(path, sizeof(path), "%s_%dhz.wav", name, static_cast<int>(hz));
	write_wav(path, run.audio, kTimedSamples);
	delete[] run.audio;
}

constexpr VaJob kVaJobs[] = {
    {.name = "va_saw", .two_oscillators = false, .sync = false},
    {.name = "va_saw_square", .two_oscillators = true, .sync = false},
    {.name = "va_saw_sync", .two_oscillators = false, .sync = true},
};

using deluge::dsp::fixed::sid::Chip;
using deluge::dsp::fixed::sid::Wave;
constexpr SidJob kSidJobs[] = {
    {.name = "sid_saw", .wave = Wave::SAW, .chip = Chip::MOS6581, .second_heard = false, .sync = false, .ring = false},
    {.name = "sid_pulse",
     .wave = Wave::PULSE,
     .chip = Chip::MOS6581,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_triangle",
     .wave = Wave::TRIANGLE,
     .chip = Chip::MOS6581,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_noise",
     .wave = Wave::NOISE,
     .chip = Chip::MOS6581,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_st_6581",
     .wave = Wave::SAW_TRIANGLE,
     .chip = Chip::MOS6581,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_pt_8580",
     .wave = Wave::PULSE_TRIANGLE,
     .chip = Chip::MOS8580,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_ps_8580",
     .wave = Wave::PULSE_SAW,
     .chip = Chip::MOS8580,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_pst_8580",
     .wave = Wave::PULSE_SAW_TRIANGLE,
     .chip = Chip::MOS8580,
     .second_heard = false,
     .sync = false,
     .ring = false},
    {.name = "sid_saw_pulse",
     .wave = Wave::SAW,
     .chip = Chip::MOS6581,
     .second_heard = true,
     .sync = false,
     .ring = false},
    {.name = "sid_saw_sync",
     .wave = Wave::SAW,
     .chip = Chip::MOS6581,
     .second_heard = false,
     .sync = true,
     .ring = false},
    {.name = "sid_triangle_ring",
     .wave = Wave::TRIANGLE,
     .chip = Chip::MOS6581,
     .second_heard = false,
     .sync = false,
     .ring = true},
};

constexpr PartsJob kPartsJobs[] = {
    {.name = "parts_voice", .filter = false, .sync = false, .slow_envelope = false},
    {.name = "parts_voice_slowenv", .filter = false, .sync = false, .slow_envelope = true},
    {.name = "parts_voice_filter", .filter = true, .sync = false, .slow_envelope = false},
    {.name = "parts_voice_filter_slowenv", .filter = true, .sync = false, .slow_envelope = true},
    {.name = "parts_voice_sync_filter", .filter = true, .sync = true, .slow_envelope = false},
};

constexpr ChipJob kChipJobs[] = {
    {.name = "chip_fast_1v", .sampling = Sampling::FAST, .voices = 1, .filter = false, .sync = false},
    {.name = "chip_fast_1v_filter", .sampling = Sampling::FAST, .voices = 1, .filter = true, .sync = false},
    {.name = "chip_fast_1v_sync_filter", .sampling = Sampling::FAST, .voices = 1, .filter = true, .sync = true},
    {.name = "chip_resamp_int_1v",
     .sampling = Sampling::RESAMPLE_INTERPOLATE,
     .voices = 1,
     .filter = false,
     .sync = false},
    {.name = "chip_fast_3v_filter", .sampling = Sampling::FAST, .voices = 3, .filter = true, .sync = false},
    {.name = "chip_interp_3v_filter", .sampling = Sampling::INTERPOLATE, .voices = 3, .filter = true, .sync = false},
    {.name = "chip_resamp_int_3v_filter",
     .sampling = Sampling::RESAMPLE_INTERPOLATE,
     .voices = 3,
     .filter = true,
     .sync = false},
    {.name = "chip_resamp_fast_3v_filter",
     .sampling = Sampling::RESAMPLE_FAST,
     .voices = 3,
     .filter = true,
     .sync = false},
};

/// The SID engine with the SID filter on it: what one Deluge voice costs, oscillators and filter
struct FilteredSidJob {
	SidJob job;
	SidFilterMode filter;
	bool configure_each_block = false; ///< As a voice does (render_sid())
};
constexpr FilteredSidJob kFilteredSidJobs[] = {
    {{.name = "sid_saw_f6581",
      .wave = Wave::SAW,
      .chip = Chip::MOS6581,
      .second_heard = false,
      .sync = false,
      .ring = false},
     SidFilterMode::MOS6581},
    {{.name = "sid_saw_f8580",
      .wave = Wave::SAW,
      .chip = Chip::MOS8580,
      .second_heard = false,
      .sync = false,
      .ring = false},
     SidFilterMode::MOS8580},
    {{.name = "sid_saw_pulse_f6581",
      .wave = Wave::SAW,
      .chip = Chip::MOS6581,
      .second_heard = true,
      .sync = false,
      .ring = false},
     SidFilterMode::MOS6581},
    {{.name = "sid_saw_f6581_cfg",
      .wave = Wave::SAW,
      .chip = Chip::MOS6581,
      .second_heard = false,
      .sync = false,
      .ring = false},
     SidFilterMode::MOS6581,
     true},
    {{.name = "sid_saw_f8580_cfg",
      .wave = Wave::SAW,
      .chip = Chip::MOS8580,
      .second_heard = false,
      .sync = false,
      .ring = false},
     SidFilterMode::MOS8580,
     true},
};

constexpr float kPitches[2] = {110.f, 1760.f};

/// Renders in short calls, as the Deluge makes them: 16 samples, and 13 (not a multiple of 4, as a call cut short at a
/// song tick isn't)
struct ShortJob {
	FilteredSidJob job;
	int block_length;
};
constexpr SidJob kSawPulse{.name = "sid_saw_pulse_b16",
                           .wave = Wave::SAW,
                           .chip = Chip::MOS6581,
                           .second_heard = true,
                           .sync = false,
                           .ring = false};
constexpr ShortJob kShortJobs[] = {
    {{{.name = "sid_saw_b16", .wave = Wave::SAW, .chip = Chip::MOS6581}, SidFilterMode::NONE}, 16},
    {{{.name = "sid_saw_b13", .wave = Wave::SAW, .chip = Chip::MOS6581}, SidFilterMode::NONE}, 13},
    {{kSawPulse, SidFilterMode::NONE}, 16},
    {{{.name = "sid_saw_pulse_b13", .wave = Wave::SAW, .chip = Chip::MOS6581, .second_heard = true},
      SidFilterMode::NONE},
     13},
    {{{.name = "sid_pt_8580_b13", .wave = Wave::PULSE_TRIANGLE, .chip = Chip::MOS8580}, SidFilterMode::NONE}, 13},
    {{{.name = "sid_saw_f6581_b13", .wave = Wave::SAW, .chip = Chip::MOS6581}, SidFilterMode::MOS6581}, 13},
    {{{.name = "sid_saw_f8580_b13", .wave = Wave::SAW, .chip = Chip::MOS8580}, SidFilterMode::MOS8580}, 13},
};

/// The VA engine's oscillators in short calls, the same way
struct ShortVaJob {
	VaJob job;
	int block_length;
};
constexpr ShortVaJob kShortVaJobs[] = {
    {{.name = "va_saw_b16", .two_oscillators = false, .sync = false}, 16},
    {{.name = "va_saw_b13", .two_oscillators = false, .sync = false}, 13},
    {{.name = "va_saw_square_b13", .two_oscillators = true, .sync = false}, 13},
};

/// A render's fixed cost a call and its cost a sample, in instructions, from the same render in kBlock and 16-sample
/// calls: cost = per call · calls + per sample · samples
void report_fixed(const char* name, const Run& whole, const Run& short_calls) {
	delete[] whole.audio;
	delete[] short_calls.audio;
	constexpr int kWholeCalls = kTimedBlocks;
	constexpr int kShortCalls = kTimedBlocks * (kBlock / 16);
	const auto per_call = static_cast<int32_t>((static_cast<int64_t>(short_calls.instructions) - whole.instructions)
	                                           / (kShortCalls - kWholeCalls));
	const int64_t per_sample_tenths =
	    ((static_cast<int64_t>(whole.instructions) - (static_cast<int64_t>(per_call) * kWholeCalls)) * 10)
	    / kTimedSamples;
	std::printf("  %-32s %7ld a call, %4ld.%ld a sample\n", name, static_cast<long>(per_call),
	            static_cast<long>(per_sample_tenths / 10), static_cast<long>(per_sample_tenths % 10));
}

constexpr FpChipJob kFpChipJobs[] = {
    {.name = "fp6581_dec_1v", .mos8580 = false, .sampling = FpSampling::DECIMATE, .voices = 1, .filter = false},
    {.name = "fp6581_dec_1v_filter", .mos8580 = false, .sampling = FpSampling::DECIMATE, .voices = 1, .filter = true},
    {.name = "fp6581_dec_3v_filter", .mos8580 = false, .sampling = FpSampling::DECIMATE, .voices = 3, .filter = true},
    {.name = "fp6581_res_1v_filter", .mos8580 = false, .sampling = FpSampling::RESAMPLE, .voices = 1, .filter = true},
    {.name = "fp6581_res_3v_filter", .mos8580 = false, .sampling = FpSampling::RESAMPLE, .voices = 3, .filter = true},
    {.name = "fp8580_dec_3v_filter", .mos8580 = true, .sampling = FpSampling::DECIMATE, .voices = 3, .filter = true},
    {.name = "fp8580_res_3v_filter", .mos8580 = true, .sampling = FpSampling::RESAMPLE, .voices = 3, .filter = true},
};

} // namespace

int main() {
	counter_on();
	// First, before anything else builds reSIDfp's shared tables
	const FpSetup fp = fp_setup();
	std::printf("instructions per sample, over %d samples after a note-on block\n\n", kTimedSamples);
	std::printf("%-28s %8s %9s %9s %6s\n", "render", "note", "per smp", "vs va_saw", "peak");
	for (int pitch = 0; pitch < 2; pitch++) {
		const float hz = kPitches[pitch];
		for (const VaJob& job : kVaJobs) {
			report(job.name, pitch, hz, render_va(job, hz));
		}
		for (const SidJob& job : kSidJobs) {
			report(job.name, pitch, hz, render_sid(job, hz));
		}
		for (const PartsJob& job : kPartsJobs) {
			report(job.name, pitch, hz, render_parts(job, hz));
		}
		for (const ChipJob& job : kChipJobs) {
			report(job.name, pitch, hz, render_chip(job, hz));
		}
		for (const FilteredSidJob& job : kFilteredSidJobs) {
			report(job.job.name, pitch, hz, render_sid(job.job, hz, job.filter, job.configure_each_block));
		}
		for (const ShortVaJob& job : kShortVaJobs) {
			report(job.job.name, pitch, hz, render_va(job.job, hz, job.block_length));
		}
		for (const ShortJob& job : kShortJobs) {
			report(job.job.job.name, pitch, hz,
			       render_sid(job.job.job, hz, job.job.filter, job.job.configure_each_block, job.block_length));
		}
		for (const FpChipJob& job : kFpChipJobs) {
			report(job.name, pitch, hz, render_fp_chip(job, hz));
		}
		std::printf("\n");
	}

	std::printf("memory\n");
	std::printf("  sizeof(SID)                        %7d bytes\n", sid_object_bytes());
	std::printf("  one voice's parts (Voice)          %7d bytes\n", parts_object_bytes(false, false));
	std::printf("  ... with a Filter                  %7d bytes\n", parts_object_bytes(true, false));
	std::printf("  ... with a sync master and Filter  %7d bytes\n", parts_object_bytes(true, true));
	const char* names[] = {"FAST", "INTERPOLATE", "RESAMPLE_INTERPOLATE", "RESAMPLE_FAST"};
	const Sampling samplings[] = {Sampling::FAST, Sampling::INTERPOLATE, Sampling::RESAMPLE_INTERPOLATE,
	                              Sampling::RESAMPLE_FAST};
	for (int i = 0; i < 4; i++) {
		std::printf("  chip heap, %-22s  %7d bytes\n", names[i], chip_heap_bytes(samplings[i]));
	}
	std::printf("SID filter\n");
	std::printf("  configure(), 6581                  %7lu instructions a call\n",
	            static_cast<unsigned long>(sid_filter_configure_instructions(SidFilterMode::MOS6581)));
	std::printf("  configure(), 8580                  %7lu instructions a call\n",
	            static_cast<unsigned long>(sid_filter_configure_instructions(SidFilterMode::MOS8580)));
	std::printf("  fixed cost, 110 Hz, from %d- and 16-sample calls\n", kBlock);
	const float low = kPitches[0];
	report_fixed("va_saw", render_va(kVaJobs[0], low), render_va(kVaJobs[0], low, 16));
	report_fixed("va_saw_square", render_va(kVaJobs[1], low), render_va(kVaJobs[1], low, 16));
	report_fixed("sid_saw", render_sid(kSidJobs[0], low), render_sid(kSidJobs[0], low, SidFilterMode::NONE, false, 16));
	report_fixed("sid_saw_pulse", render_sid(kSawPulse, low),
	             render_sid(kSawPulse, low, SidFilterMode::NONE, false, 16));
	report_fixed("sid_saw_f6581 (filter included)", render_sid(kSidJobs[0], low, SidFilterMode::MOS6581),
	             render_sid(kSidJobs[0], low, SidFilterMode::MOS6581, false, 16));
	std::printf("reSIDfp\n");
	std::printf("  sizeof(SID)                        %7d bytes\n", fp.sid_object_bytes);
	std::printf("  first chip, with the shared tables %7d bytes\n", fp.first_heap_bytes);
	std::printf("  each chip after                    %7d bytes\n", fp.each_heap_bytes);
	std::printf("  first chip's setup                 %7lu instructions\n",
	            static_cast<unsigned long>(fp.first_instructions));
	return 0;
}
