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
/// @brief The physical engine's routings (src/dsp/fixed/osc/physical/part.h's Routing): which exciters feed which
/// resonators, each at its own scale.

#include "cppspec.hpp"
#include "physical_support.h"
#include <utility>

namespace {

using namespace physical_spec_support;
using engine::Routing;

/// @p samples of a part with sources @p a and @p b (either null to leave it out) under @p routing, in blocks of
/// @p block, as floats at full scale 1
std::vector<double> render_two(Routing routing, Voice* a, Voice* b, int samples, int block = 128) {
	engine::Scratch scratch{};
	std::vector<double> out;
	alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
	for (int done = 0; done < samples; done += block) {
		const int n = std::min(block, samples - done);
		engine::render_part({a != nullptr ? &a->setup : nullptr, b != nullptr ? &b->setup : nullptr}, routing,
		                    std::span{reinterpret_cast<deluge::dsp::q31*>(buffer.data()), static_cast<size_t>(n)},
		                    engine::Output::REPLACE, scratch);
		for (int i = 0; i < n; i++) {
			out.push_back(buffer[i] * 0x1p-31);
		}
	}
	return out;
}

/// The furthest @p a is from @p b plus @p c, sample for sample
double furthest_from_sum(const std::vector<double>& a, const std::vector<double>& b, const std::vector<double>& c) {
	double furthest = 0.;
	for (size_t i = 0; i < a.size(); i++) {
		furthest = std::max(furthest, std::abs(a[i] - (b[i] + c[i])));
	}
	return furthest;
}

/// The shape that puts a strike at @p position of the way along (part.cpp's strike_position())
float shape_for(float position) {
	return (position - 0.05f) / 0.45f;
}

} // namespace

describe physical_routing(
    "Physical engine: routing", $ {
	    it(
	        "renders Pairs as before", _ {
		        // Two different sources, in blocks that end partway through an eight
		        Voice a{Exciter::PLUCK, Resonator::STRING, 220., 0.2f, 0.3f, 0.2f, 0.1f};
		        a.setup.exciter_params.shape = 0.3f;
		        Voice b{Exciter::STRIKE, Resonator::BAR, 330., 0.3f, 0.5f};
		        b.setup.exciter_params.shape = 0.5f;
		        b.state = engine::SourceState::starting(9);
		        b.state.retrigger();
		        for (Voice* v : {&a, &b}) {
			        v->setup.gain = {kTypicalGain, kTypicalGain};
		        }
		        Voice a_alone{a};
		        Voice b_alone{b};
		        const std::vector<double> both = render_two(Routing::PAIRS, &a, &b, 8820, 37);
		        const std::vector<double> first = render_two(Routing::PAIRS, &a_alone, nullptr, 8820, 37);
		        const std::vector<double> second = render_two(Routing::PAIRS, nullptr, &b_alone, 8820, 37);
		        expect(peak(first)).to_be_greater_than(1e-3);
		        expect(peak(second)).to_be_greater_than(1e-3);
		        expect(furthest_from_sum(both, first, second)).to_equal(0.);
	        });

	    it(
	        "plays one exciter into two identical resonators twice as loud", _ {
		        Voice a{Exciter::STRIKE, Resonator::STRING, 220., 0.2f, 0.3f};
		        a.setup.gain = {kTypicalGain, kTypicalGain};
		        Voice b{a};
		        b.setup.exciter_on = false;
		        Voice alone{a};
		        const std::vector<double> parallel = render_two(Routing::PARALLEL, &a, &b, 8820);
		        const std::vector<double> pairs = render_two(Routing::PAIRS, &alone, nullptr, 8820);
		        expect(peak(pairs)).to_be_between(1e-3, 0.4);
		        expect(furthest_from_sum(parallel, pairs, pairs)).to_equal(0.);
	        });

	    it(
	        "scales a strike for each resonator it feeds", _ {
		        // The strike's rendered for its own string, and scaled into the bar by 28·step as the bar's own would
		        // be. The string's struck along its length, so its comb runs, but not on what the bar takes in
		        Voice a{Exciter::STRIKE, Resonator::STRING, 220., 0.2f, 0.3f, 0.5f};
		        a.setup.exciter_params.shape = 0.3f;
		        Voice b{Exciter::STRIKE, Resonator::BAR, 220., 0.3f, 0.5f};
		        b.setup.ratio = 1.5f;
		        b.setup.exciter_on = false;
		        Voice reference{Exciter::STRIKE, Resonator::BAR, 220., 0.3f, 0.5f, 0.5f};
		        reference.setup.ratio = 1.5f;
		        for (Voice* v : {&a, &b, &reference}) {
			        v->setup.gain = {kTypicalGain, kTypicalGain};
		        }
		        Voice a_alone{a};
		        const std::vector<double> parallel = render_two(Routing::PARALLEL, &a, &b, 8820);
		        const std::vector<double> string = render_two(Routing::PAIRS, &a_alone, nullptr, 8820);
		        const std::vector<double> bar = render_two(Routing::PAIRS, &reference, nullptr, 8820);
		        expect(peak(bar)).to_be_greater_than(1e-3);
		        expect(furthest_from_sum(parallel, string, bar)).to_be_less_than(1e-5 * peak(bar));
	        });

	    it(
	        "makes up each exciter's level at the resonator's position", _ {
		        // Resonator 1 is fed only by exciter 2, a dull pluck, at exciter 1's position; resonator 2, fed by
		        // exciter 2 alone, is what Pairs renders of source 2, and is taken back out
		        for (const Resonator resonator : {Resonator::BAR, Resonator::STRING}) {
			        for (const float shape : {0.6f, 0.1f}) {
				        Voice a{Exciter::PLUCK, resonator, 220., 0.3f, 0.5f, 0.f, 0.6f};
				        a.setup.exciter_on = false;
				        a.setup.exciter_params.shape = shape;
				        Voice b{Exciter::PLUCK, Resonator::BELL, 220., 0.4f, 0.5f, 0.f, -0.8f};
				        b.setup.exciter_params.shape = 0.2f;
				        Voice reference{Exciter::PLUCK, resonator, 220., 0.3f, 0.5f, 0.f, -0.8f};
				        reference.setup.exciter_params.shape = shape;
				        for (Voice* v : {&a, &b, &reference}) {
					        v->setup.gain = {kTypicalGain, kTypicalGain};
				        }
				        Voice b_alone{b};
				        const std::vector<double> parallel = render_two(Routing::PARALLEL, &a, &b, 8820);
				        const std::vector<double> bell = render_two(Routing::PAIRS, nullptr, &b_alone, 8820);
				        const std::vector<double> struck = render_two(Routing::PAIRS, &reference, nullptr, 8820);
				        expect(peak(struck)).to_be_greater_than(1e-3);
				        expect(furthest_from_sum(parallel, bell, struck)).to_be_less_than(1e-4 * peak(struck));
			        }
		        }
	        });

	    it(
	        "doesn't jump when one exciter ends", _ {
		        // A soft strike, some 400 samples long, and noise, both into one undamped bar, a period a block so a
		        // block's RMS doesn't hang on where the ring's phase falls. Resonator 2 is off, so the noise also comes
		        // out as it is
		        constexpr double kHz = kSampleRate / 128.;
		        constexpr int kBlock = 128;
		        constexpr auto kSamples = static_cast<int>(kSampleRate);
		        const auto make = [&](float noise_gain, float damping) {
			        Voice a{Exciter::STRIKE, Resonator::BAR, kHz, damping, 0.5f, -1.f};
			        a.setup.exciter_params.shape = shape_for(0.4f);
			        a.setup.gain = {kTypicalGain, kTypicalGain};
			        Voice b{Exciter::NOISE, Resonator::OFF, kHz, 0.f, 0.f, 1.f, 0.5f};
			        b.state = engine::SourceState::starting(9);
			        b.state.retrigger();
			        b.setup.gain = {noise_gain, noise_gain};
			        return std::pair{a, b};
		        };
		        // Under quiet noise, so its own ups and downs from block to block don't swamp the ring's: the bar's
		        // part (the whole less what Pairs renders of the noise as it is) doesn't jump
		        {
			        auto [a, b] = make(0x1p20f, 0.f);
			        Voice b_dry{b};
			        const std::vector<double> out = render_two(Routing::PARALLEL, &a, &b, kSamples, kBlock);
			        const std::vector<double> dry = render_two(Routing::PAIRS, nullptr, &b_dry, kSamples, kBlock);
			        std::vector<double> bar(out.size());
			        for (size_t i = 0; i < out.size(); i++) {
				        bar[i] = out[i] - dry[i];
			        }
			        const std::span<const double> all{bar};
			        // The strike's over within its fourth block
			        expect(a.state.exciter.position == engine::ExciterState::kOver).to_be_true();
			        double worst = 0.;
			        for (size_t block = 4; (block + 1) * kBlock <= bar.size(); block++) {
				        const double before = rms(all.subspan((block - 1) * kBlock, kBlock));
				        const double now = rms(all.subspan(block * kBlock, kBlock));
				        worst = std::max(worst, std::abs(20. * std::log10(now / before)));
			        }
			        expect(rms(all.subspan(4 * kBlock, kBlock))).to_be_greater_than(1e-4);
			        expect(worst).to_be_less_than(1.);
		        }
		        // As loud as the strike, into a damped bar, which rounding builds up in less: the noise goes into the
		        // bar at its own make-up whether the strike's running or not, so the whole is the strike's part and the
		        // noise's (with the strike silent). The noise made up by the running exciter's
		        // bandwidth is 1.5e-5 out; rounding leaves this 2e-7
		        {
			        auto [a, b] = make(kTypicalGain, 1.f);
			        Voice a_alone{a};
			        Voice a_silent{a};
			        a_silent.setup.exciter_on = false;
			        Voice b_alone{b};
			        const std::vector<double> out = render_two(Routing::PARALLEL, &a, &b, kSamples, kBlock);
			        const std::vector<double> struck = render_two(Routing::PAIRS, &a_alone, nullptr, kSamples, kBlock);
			        const std::vector<double> noise =
			            render_two(Routing::PARALLEL, &a_silent, &b_alone, kSamples, kBlock);
			        expect(furthest_from_sum(out, struck, noise)).to_be_less_than(1e-4 * peak(out));
		        }
	        });

	    it(
	        "passes each exciter out once with both resonators off", _ {
		        // An OFF resonator takes in only its own exciter, as in Pairs
		        Voice a{Exciter::STRIKE, Resonator::OFF, 220., 0.f, 0.f, 0.5f};
		        Voice b{Exciter::NOISE, Resonator::OFF, 330., 0.f, 0.f, 1.f, 0.5f};
		        b.state = engine::SourceState::starting(9);
		        b.state.retrigger();
		        for (Voice* v : {&a, &b}) {
			        v->setup.gain = {kTypicalGain, kTypicalGain};
		        }
		        Voice a_pairs{a};
		        Voice b_pairs{b};
		        const std::vector<double> parallel = render_two(Routing::PARALLEL, &a, &b, 4410, 37);
		        const std::vector<double> pairs = render_two(Routing::PAIRS, &a_pairs, &b_pairs, 4410, 37);
		        expect(peak(pairs)).to_be_greater_than(1e-3);
		        expect(parallel == pairs).to_be_true();
	        });

	    context(
	        "physical_position_makeup: a modal resonator's make-up at a position", _ {
		        it(
		            "agrees with the make-up the input coefficients fold in", _ {
			            namespace mi = engine::modal_internal;
			            constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
			            constexpr float kStructure = 0.5f;
			            bool agrees = true;
			            for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
				            const std::array<Argon<float>, 2> ratios =
				                mi::modal_ratios(family, mi::family_bends(family, kStructure));
				            const float half_angle = mi::modal_half_angle(increment);
				            const std::array<Argon<float>, 2> sine{mi::modal_sine(ratios[0], half_angle),
				                                                   mi::modal_sine(ratios[1], half_angle)};
				            expect(mi::position_makeup(family, ratios, kStructure, 0.f, 16.f)).to_equal(1.f);
				            for (const float position : {0.1f, 0.3f, 0.5f}) {
					            for (const float bandwidth : {2.f, 16.f, 64.f}) {
						            const std::array<float, 8> made = unpack(
						                mi::modal_input_coeffs(family, ratios, sine, kStructure, position, bandwidth));
						            // The same weights as struck at the position, not made up
						            const mi::Family& modes = mi::family_of(family);
						            const float blend = mi::structure_blend(kStructure);
						            Argon<float> power{0.f};
						            Argon<float> struck{0.f};
						            std::array<Argon<float>, 2> plain;
						            for (size_t h = 0; h < 2; h++) {
							            const Argon<float> w0 = Argon<float>::Load(&modes.weights[0][4 * h]);
							            Argon<float> weights =
							                w0.MultiplyAdd(Argon<float>::Load(&modes.weights[1][4 * h]) - w0, blend)
							                * mi::kInputLevel;
							            weights = mi::modal_input_weights(ratios[h], weights, position, 1.f / bandwidth,
							                                              power, struck);
							            plain[h] = sine[h] * weights;
						            }
						            const std::array<float, 8> unmade = unpack(plain);
						            const float makeup =
						                mi::position_makeup(family, ratios, kStructure, position, bandwidth);
						            agrees = agrees && makeup >= 1.f && makeup <= 8.f;
						            for (size_t i = 0; i < 8; i++) {
							            const double want = static_cast<double>(unmade[i]) * makeup;
							            agrees = agrees
							                     && std::abs(static_cast<double>(made[i]) - want)
							                            <= 1e-6 * std::abs(want) + 1e-30;
						            }
					            }
				            }
			            }
			            expect(agrees).to_be_true();
		            });
	        });
    });

CPPSPEC_SPEC(physical_routing)
