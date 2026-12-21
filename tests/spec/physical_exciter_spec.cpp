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
/// @brief The physical engine's exciters (src/dsp/fixed/osc/physical): strikes and plucks as long as they're meant
/// to be, noise and dust, and the saturation that keeps a hard strike in bounds.

#include "cppspec.hpp"
#include "physical_support.h"

namespace {

using namespace physical_spec_support;

struct ExciterRender {
	engine::ExciterState state;
	std::vector<float> output;
	std::vector<float> next;
};

ExciterRender render_exciter_blocks(const engine::ExciterCoeffs& coeffs, int samples, int block) {
	ExciterRender result{.state = engine::SourceState::starting(17).exciter,
	                     .output = std::vector<float>(samples),
	                     .next = std::vector<float>(128)};
	alignas(16) std::array<float, engine::kMaxBlock> output{};
	for (int done = 0; done < samples; done += block) {
		const int n = std::min(block, samples - done);
		engine::render_exciter(coeffs, 0.75f, n, result.state, output.data());
		std::copy_n(output.begin(), n, result.output.begin() + done);
	}
	engine::render_exciter(coeffs, 0.75f, 128, result.state, output.data());
	std::copy_n(output.begin(), 128, result.next.begin());
	return result;
}

} // namespace

describe physical_exciter(
    "Physical engine: exciters", $ {
	    it(
	        "soft-clips an exciter's output to its ceiling, hardly touching what's well under it", _ {
		        constexpr float ceiling = 0.5f;
		        alignas(16) std::array<float, 64> x{};
		        for (size_t i = 0; i < x.size(); i++) {
			        x[i] = (static_cast<float>(i) - 32.f) * (4.f * ceiling / 32.f); // −4 to +4 times the ceiling
		        }
		        std::array<float, 64> y = x;
		        engine::saturate(y.data(), static_cast<int32_t>(y.size()), ceiling);
		        for (size_t i = 0; i < x.size(); i++) {
			        expect(std::abs(static_cast<double>(y[i]))).to_be_less_than(ceiling * 1.0001);
			        if (std::abs(x[i]) <= 0.3f * ceiling) {
				        expect(std::abs(static_cast<double>(y[i] - x[i]))).to_be_less_than(0.01 * ceiling);
			        }
			        if (i > 0) {
				        expect(static_cast<double>(y[i])).to_be_greater_than(static_cast<double>(y[i - 1]) - 1e-7);
			        }
		        }
	        });

	    it(
	        "saturates a hard strike so a string peaks at about its exciter's gain, not twice it", _ {
		        constexpr float gain = 0x1p22f;
		        for (const double hz : {65.41, 261.63, 1046.5}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.5f, 0.f, 1.f};
			        const double loudest = peak(voice.render(22050, 128, gain)) / (gain * 0x1p-31);
			        if constexpr (engine::kSaturateExciters) {
				        expect(loudest).to_be_less_than(engine::kExciterCeiling * 1.05);
			        }
			        else {
				        expect(loudest).to_be_greater_than(1.5);
			        }
		        }
	        });

	    it(
	        "strikes and plucks for as long as they're meant to, then has nothing more", _ {
		        engine::ExciterState state = engine::SourceState::starting(3).exciter;
		        alignas(16) std::array<float, engine::kMaxBlock> out{};
		        const engine::ExciterCoeffs strike{.type = Exciter::STRIKE,
		                                           .length = 200,
		                                           .step = 1.f / 200.f,
		                                           .threshold = 0,
		                                           .pole = 0.f,
		                                           .level = 1.f};
		        expect(engine::render_exciter(strike, 1.f, 128, state, out.data())).to_be_true();
		        expect(engine::render_exciter(strike, 1.f, 128, state, out.data())).to_be_true();
		        expect(engine::render_exciter(strike, 1.f, 128, state, out.data())).to_be_false();
		        // Noise goes on
		        const engine::ExciterCoeffs noise{
		            .type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = 0, .pole = 0.5f, .level = 1.f};
		        for (int block = 0; block < 10; block++) {
			        expect(engine::render_exciter(noise, 1.f, 128, state, out.data())).to_be_true();
		        }
	        });

	    it(
	        "keeps noise, dust and a pluck the same in blocks of whole eights, and unbroken in any others", _ {
		        constexpr float kPole = 0.73f;
		        constexpr uint32_t kDust = 0x7F000000u; // lets under 1 in 100 through
		        constexpr int kSamples = 992;
		        const std::array<engine::ExciterCoeffs, 3> exciters{{
		            {.type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = 0, .pole = kPole, .level = 1.f},
		            {.type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = kDust, .pole = kPole, .level = 1.f},
		            {.type = Exciter::PLUCK,
		             .length = 1000,
		             .step = 1.f / 1000.f,
		             .threshold = 0,
		             .pole = kPole,
		             .level = 1.f},
		        }};
		        // What a sample can add to the lowpass: (1 − pole) times render_exciter_blocks()'s gain
		        constexpr float kStep = (1.f - kPole) * 0.75f;
		        bool same = true;
		        bool unbroken = true;
		        for (const auto& exciter : exciters) {
			        const ExciterRender reference = render_exciter_blocks(exciter, kSamples, 128);
			        // Whole eights: the same noise, to a rounding
			        for (const int block : {8, 32, 64}) {
				        const ExciterRender rendered = render_exciter_blocks(exciter, kSamples, block);
				        same = same && rendered.state.noise == reference.state.noise;
				        same = same && rendered.state.position == reference.state.position;
				        same = same && std::abs(rendered.state.lowpass - reference.state.lowpass) < 1e-6f;
				        for (int i = 0; i < kSamples; i++) {
					        same = same && std::abs(rendered.output[i] - reference.output[i]) < 1e-6f;
				        }
				        for (int i = 0; i < 128; i++) {
					        same = same && std::abs(rendered.next[i] - reference.next[i]) < 1e-6f;
				        }
			        }
			        // Any others: other noise, but each sample still the lowpass's last output times its pole plus
			        // what one sample of that noise can add, across every block's end. For a pluck that's as much as
			        // is left of its fade. For dust it's a whole click or nothing
			        double reference_power = 0.;
			        for (int i = 0; i < kSamples; i++) {
				        reference_power += static_cast<double>(reference.output[i]) * reference.output[i];
			        }
			        for (const int block : {4, 36, 37, 125, 128}) {
				        const ExciterRender rendered = render_exciter_blocks(exciter, kSamples, block);
				        unbroken = unbroken && rendered.state.position == reference.state.position;
				        double power = 0.;
				        for (int i = 1; i < kSamples; i++) {
					        const float added = std::abs(rendered.output[i] - (kPole * rendered.output[i - 1]));
					        const float fade =
					            exciter.type == Exciter::PLUCK ? 1.f - (static_cast<float>(i) * exciter.step) : 1.f;
					        unbroken = unbroken && added <= (kStep * fade) + 1e-5f;
					        if (exciter.threshold != 0) {
						        const float click = kStep * (static_cast<float>(exciter.threshold) / 2147483648.f);
						        unbroken = unbroken && (added < 1e-5f || added >= click - 1e-5f);
					        }
					        power += static_cast<double>(rendered.output[i]) * rendered.output[i];
				        }
				        // And about as loud
				        unbroken = unbroken && power > reference_power * 0.5 && power < reference_power * 2.;
			        }
		        }
		        expect(unbroken).to_be_true();
		        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f};
		        engine::Scratch scratch{};
		        scratch.blocks[0].fill(123.f);
		        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
		        engine::render_part(
		            {&voice.setup, nullptr}, engine::Routing::PAIRS,
		            std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(37)},
		            engine::Output::REPLACE, scratch);
		        for (int i = 37; i < 40; i++) {
			        same = same && scratch.blocks[0][i] == 0.f;
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "thins noise to dust at the bottom of its timbre", _ {
		        Voice dust{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, -1.f, 1.f};
		        const std::vector<double> out = dust.render(static_cast<int>(kSampleRate));
		        const auto clicks = std::count_if(out.begin(), out.end(), [](double v) { return std::abs(v) > 0.01; });
		        // 1 in 4096 let through: about 11 a second, each smeared over a few samples by the lowpass
		        expect(static_cast<double>(clicks)).to_be_between(2., 200.);
	        });
    });

CPPSPEC_SPEC(physical_exciter)
