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
/// @brief The physical engine's render timings on the host, cached against recomputed, printed only when
/// DELUGE_PHYSICAL_BENCH is set.

#include "cppspec.hpp"
#include "physical_support.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace {

using namespace physical_spec_support;

struct RenderTiming {
	double nanosecondsPerSample;
	double worstBlockNanoseconds;
};

void set_bench_controls(Voice& voice, int block, bool modulated) {
	voice.setup.increment = increment_of(220.);
	if (!modulated) {
		return;
	}
	voice.setup.increment += static_cast<uint32_t>(block % 31) * 12000u;
	voice.setup.resonator_params.colour = 0.1f + static_cast<float>(block % 13) * 0.001f;
	voice.setup.resonator_params.shape = 0.4f + static_cast<float>(block % 17) * 0.001f;
	voice.setup.exciter_params.colour = static_cast<float>(block % 9) * 0.01f;
	voice.setup.exciter_params.shape = static_cast<float>(block % 11) * 0.02f;
}

double render_timed(Voice& voice, engine::Scratch& scratch, std::array<int32_t, engine::kMaxBlock>& output, int block,
                    bool forceRecompute) {
	if (forceRecompute) {
		voice.state.coefficients.kind = engine::CoefficientCache::Kind::NONE;
	}
	const auto start = std::chrono::steady_clock::now();
	engine::render_part({&voice.setup, nullptr}, engine::Routing::PAIRS,
	                    std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(block)},
	                    engine::Output::REPLACE, scratch);
	return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
}

RenderTiming measure_onset(Voice& voice, int block, bool forceRecompute, bool modulated) {
	constexpr int kIterations = 128;
	engine::Scratch scratch{};
	alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
	double total = 0.;
	double worst = 0.;
	for (int i = 0; i < kIterations; i++) {
		set_bench_controls(voice, i, modulated);
		voice.state = engine::SourceState::starting(static_cast<uint32_t>(i * 16));
		voice.state.retrigger();
		std::fill(voice.line.begin(), voice.line.end(), 0.f);
		const double elapsed = render_timed(voice, scratch, output, block, forceRecompute);
		total += elapsed;
		worst = std::max(worst, elapsed);
	}
	return {total / (kIterations * block), worst};
}

RenderTiming measure_steady(Voice& voice, int block, bool forceRecompute, bool modulated) {
	constexpr int kIterations = 256;
	engine::Scratch scratch{};
	alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
	double total = 0.;
	double worst = 0.;
	for (int i = 16; i < 16 + kIterations; i++) {
		set_bench_controls(voice, i, modulated);
		const double elapsed = render_timed(voice, scratch, output, block, forceRecompute);
		total += elapsed;
		worst = std::max(worst, elapsed);
	}
	return {total / (kIterations * block), worst};
}

} // namespace

describe physical_bench(
    "Physical engine: host timings", $ {
	    it(
	        "prints relative host cache timings when requested", _ {
		        if (std::getenv("DELUGE_PHYSICAL_BENCH") == nullptr) {
			        return;
		        }
		        // PhysicalVoiceMemory::Part on the 32-bit firmware: the two sources, two line pointers, two line
		        // allocations, its own allocation and two bools, rounded up to 16
		        constexpr size_t kPartStateBytes32 =
		            ((2 * sizeof(engine::SourceState) + 2 * 4 + 2 * 4 + 4 + 2 + 15) / 16) * 16;
		        constexpr size_t kTwoStringVoiceBytes32 =
		            kPartStateBytes32 + 15 + (2 * engine::kStringStorage * sizeof(float));
		        std::printf("physical-cache-size source=%zu cache=%zu part32=%zu two-string-voice32=%zu voices16=%zu\n",
		                    sizeof(engine::SourceState), sizeof(engine::CoefficientCache), kPartStateBytes32,
		                    kTwoStringVoiceBytes32, 16 * kTwoStringVoiceBytes32);

		        constexpr std::array<int, 4> kBlocks{16, 32, 64, 128};
		        for (const Resonator resonator : {Resonator::STRING, Resonator::BAR}) {
			        const char* family = resonator == Resonator::STRING ? "string" : "modal";
			        for (const int block : kBlocks) {
				        for (const bool modulated : {false, true}) {
					        Voice onsetCached{Exciter::NOISE, resonator, 220., 0.1f, 0.5f};
					        Voice onsetForced{onsetCached};
					        const RenderTiming onsetHit = measure_onset(onsetCached, block, false, modulated);
					        const RenderTiming onsetMiss = measure_onset(onsetForced, block, true, modulated);

					        Voice steadyCached{Exciter::NOISE, resonator, 220., 0.1f, 0.5f};
					        engine::Scratch scratch{};
					        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
					        for (int warm = 0; warm < 16; warm++) {
						        set_bench_controls(steadyCached, warm, modulated);
						        render_timed(steadyCached, scratch, output, block, false);
					        }
					        Voice steadyForced{steadyCached};
					        const RenderTiming steadyHit = measure_steady(steadyCached, block, false, modulated);
					        const RenderTiming steadyMiss = measure_steady(steadyForced, block, true, modulated);
					        std::printf("physical-cache %s block=%d controls=%s onset_ns/sample=%.1f/%.1f "
					                    "onset_worst_ns=%.0f/%.0f "
					                    "steady_ns/sample=%.1f/%.1f steady_worst_ns=%.0f/%.0f\n",
					                    family, block, modulated ? "modulated" : "static",
					                    onsetHit.nanosecondsPerSample, onsetMiss.nanosecondsPerSample,
					                    onsetHit.worstBlockNanoseconds, onsetMiss.worstBlockNanoseconds,
					                    steadyHit.nanosecondsPerSample, steadyMiss.nanosecondsPerSample,
					                    steadyHit.worstBlockNanoseconds, steadyMiss.worstBlockNanoseconds);
				        }
			        }
		        }
	        });
    });

CPPSPEC_SPEC(physical_bench)
