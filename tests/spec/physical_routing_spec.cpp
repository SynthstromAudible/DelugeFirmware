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
#include "dsp/fixed/osc/analog/warp.h"
#include "physical_support.h"
#include <utility>

namespace {

using namespace physical_spec_support;
using engine::Routing;

/// @p samples of a part with sources @p a and @p b (either null to leave it out) under @p routing, in blocks of
/// @p block, as floats at full scale 1. @p before_block(done) is called before each block, @p done samples in, and
/// @p after_block(scratch, n) after it
template <class Before, class After>
std::vector<double> render_two_with(Routing routing, Voice* a, Voice* b, int samples, int block, Before&& before_block,
                                    After&& after_block) {
	engine::Scratch scratch{};
	std::vector<double> out;
	alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
	for (int done = 0; done < samples; done += block) {
		const int n = std::min(block, samples - done);
		before_block(done);
		engine::render_part({a != nullptr ? &a->setup : nullptr, b != nullptr ? &b->setup : nullptr}, routing,
		                    std::span{reinterpret_cast<deluge::dsp::q31*>(buffer.data()), static_cast<size_t>(n)},
		                    engine::Output::REPLACE, scratch);
		after_block(scratch, n);
		for (int i = 0; i < n; i++) {
			out.push_back(buffer[i] * 0x1p-31);
		}
	}
	return out;
}

std::vector<double> render_two(Routing routing, Voice* a, Voice* b, int samples, int block = 128) {
	return render_two_with(routing, a, b, samples, block, [](int) {}, [](const engine::Scratch&, int) {});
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

/// The block the twang and bow specs render in
constexpr int kTwangBlock = 128;

/// Resonator 1's stretch as each block of @p seconds of a part under @p routing ends, in blocks of kTwangBlock
struct Twang {
	std::vector<float> stretch;
	size_t over; ///< The first block that ended with resonator 1's exciter's strike or pluck over
};

Twang twang_of(Routing routing, Voice* a, Voice* b, double seconds) {
	Twang twang{.stretch = {}, .over = 0};
	render_two_with(
	    routing, a, b, static_cast<int>(seconds * kSampleRate), kTwangBlock, [](int) {},
	    [&](const engine::Scratch&, int) {
		    twang.stretch.push_back(a->state.resonator.stretch);
		    if (twang.over == 0 && a->state.exciter.position == engine::ExciterState::kOver) {
			    twang.over = twang.stretch.size() - 1;
		    }
	    });
	return twang;
}

/// The block in which @p seconds falls
size_t block_at(double seconds) {
	return static_cast<size_t>(seconds * kSampleRate) / kTwangBlock;
}

/// The first block from which @p stretch stays under kStretchFloor, or its size if it never does
size_t settles_at(const std::vector<float>& stretch) {
	size_t at = stretch.size();
	while (at > 0 && stretch[at - 1] < engine::kStretchFloor) {
		at--;
	}
	return at;
}

/// The most @p stretch rises from one block to the next from block @p from on
float worst_rise(const std::vector<float>& stretch, size_t from) {
	float rise = 0.f;
	for (size_t k = from + 1; k < stretch.size(); k++) {
		rise = std::max(rise, stretch[k] - stretch[k - 1]);
	}
	return rise;
}

/// Have everything @p v keeps about its exciter's settings and scales worked out afresh in its next block
void forget_scales(Voice& v) {
	v.state.exciter.kept.valid = false;
	v.state.exciter.kept.cross_valid = false;
}

/// A bow, noise at the default osc volume, into nothing of its own (resonator 2 off), so it feeds resonator 1 in
/// Parallel and also comes out as it is
Voice bow() {
	Voice b{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, 0.f, 0.f};
	b.state = engine::SourceState::starting(9);
	b.state.retrigger();
	b.setup.gain = {kTypicalGain, kTypicalGain};
	return b;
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
		        // The two strikes differ by rounding, which the bar's ring adds to: up to 3.6e-4 of its peak, by the
		        // note
		        expect(furthest_from_sum(parallel, string, bar)).to_be_less_than(1e-3 * peak(bar));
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
			        Voice b{Exciter::NOISE, Resonator::OFF, kHz, 0.f, 0.f, 0.f, 0.5f};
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
		        Voice b{Exciter::NOISE, Resonator::OFF, 330., 0.f, 0.f, 0.f, 0.5f};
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

	    it(
	        "makes up a cross-fed periodic exciter for its target resonator", _ {
		        // Exciter 1 is rendered for its own string, heavily damped, whose sustain make-up is far less than a
		        // lightly damped bar's: it goes into the bar at the bar's make-up over the string's, as the bar's own
		        // would. Resonator 1's level is 0, so only the bar is heard
		        constexpr int kSamples = 88200;
		        Voice a{Exciter::PITCHED_NOISE, Resonator::STRING, 220., 1.f, 0.f};
		        a.setup.level = 0.f;
		        Voice b{Exciter::PITCHED_NOISE, Resonator::BAR, 220., 0.1f, 0.5f};
		        b.setup.exciter_on = false;
		        Voice reference{Exciter::PITCHED_NOISE, Resonator::BAR, 220., 0.1f, 0.5f};
		        for (Voice* v : {&a, &b, &reference}) {
			        v->setup.gain = {kTypicalGain, kTypicalGain};
		        }
		        const std::vector<double> parallel = render_two(Routing::PARALLEL, &a, &b, kSamples);
		        const std::vector<double> bar = render_two(Routing::PAIRS, &reference, nullptr, kSamples);
		        const auto held = [](const std::vector<double>& x) { return rms(std::span{x}.subspan(kSamples / 2)); };
		        expect(peak(bar)).to_be_greater_than(1e-3);
		        expect(20. * std::log10(held(parallel) / held(bar))).to_be_between(-1., 1.);
	        });

	    it(
	        "makes up nothing for a string too low for its comb", _ {
		        // Below 35.6 Hz a string's comb doesn't run (string.h's comb_delay()), so neither exciter is made up
		        // for its position: the other exciter, a dull pluck, goes in at its strike scaling alone, as it would
		        // go into the string on its own
		        constexpr double kHz = 30.;
		        Voice a{Exciter::PLUCK, Resonator::STRING, kHz, 0.3f, 0.f, 0.f, 0.6f};
		        a.setup.exciter_on = false;
		        a.setup.exciter_params.shape = 0.1f;
		        Voice b{Exciter::PLUCK, Resonator::BELL, kHz, 0.4f, 0.5f, 0.f, -0.8f};
		        b.setup.exciter_params.shape = 0.2f;
		        Voice reference{Exciter::PLUCK, Resonator::STRING, kHz, 0.3f, 0.f, 0.f, -0.8f};
		        reference.setup.exciter_params.shape = 0.1f;
		        for (Voice* v : {&a, &b, &reference}) {
			        v->setup.gain = {kTypicalGain, kTypicalGain};
		        }
		        Voice b_alone{b};
		        const std::vector<double> parallel = render_two(Routing::PARALLEL, &a, &b, 8820);
		        const std::vector<double> bell = render_two(Routing::PAIRS, nullptr, &b_alone, 8820);
		        const std::vector<double> plucked = render_two(Routing::PAIRS, &reference, nullptr, 8820);
		        expect(peak(plucked)).to_be_greater_than(1e-3);
		        expect(furthest_from_sum(parallel, bell, plucked)).to_be_less_than(1e-4 * peak(plucked));
	        });

	    it(
	        "keeps the comb's scale for its run while the other exciter feeds it", _ {
		        // Noise into a string struck near its end runs the comb on, at the scale its colour set at the run's
		        // start. Exciter 2's tone then comes in. Whether or not the noise has gone dull by then, the tone
		        // is scaled against the comb's held scale, so it comes out alike. Each tone is the whole less the noise
		        // on its own: the noise comes in every block either way. Resonator 2 is off, so the tone also comes out
		        // as it is. A tone, not a pluck, which would stiffen the string the noise has loosened, and so change
		        // how the noise rings
		        constexpr int kBlock = 128;
		        constexpr int kSamples = 22050;
		        const auto play = [&](bool tone, bool dull) {
			        Voice a{Exciter::NOISE, Resonator::STRING, 220., 0.5f, 0.f, 0.f, 1.f};
			        a.setup.exciter_params.shape = 0.1f;
			        a.setup.gain = {kQuietGain, kQuietGain};
			        Voice b{Exciter::PITCHED_NOISE, Resonator::OFF, 220., 0.f, 0.f, 0.f, 0.f};
			        b.setup.exciter_on = false;
			        b.setup.gain = {2.f * kQuietGain, 2.f * kQuietGain};
			        return render_two_with(
			            Routing::PARALLEL, &a, &b, kSamples, kBlock,
			            [&](int done) {
				            if (dull && done == 10 * kBlock) {
					            a.setup.exciter_params.colour = -1.f;
				            }
				            if (done == 12 * kBlock) {
					            b.setup.exciter_on = tone;
				            }
			            },
			            [](const engine::Scratch&, int) {});
		        };
		        const auto tone_of = [&](bool dull) {
			        const std::vector<double> both = play(true, dull);
			        const std::vector<double> noise = play(false, dull);
			        expect(peak(both)).to_be_less_than(0.99);
			        std::vector<double> tone(both.size());
			        for (size_t i = 0; i < both.size(); i++) {
				        tone[i] = both[i] - noise[i];
			        }
			        return tone;
		        };
		        const std::vector<double> bright = tone_of(false);
		        const std::vector<double> dull = tone_of(true);
		        const std::vector<double> none(bright.size(), 0.);
		        expect(peak(bright)).to_be_greater_than(1e-3);
		        expect(furthest_from_sum(dull, bright, none)).to_be_less_than(1e-4 * peak(bright));
	        });

	    it(
	        "follows every setting that moves, as if it kept none of its scales", _ {
		        // Each step moves one thing the kept settings and scales go by, a few blocks after the last
		        using Move = void (*)(Voice&, Voice&);
		        constexpr std::array<Move, 14> moves{
		            [](Voice& a, Voice&) { a.setup.exciter_params.timbre = 0.4f; },
		            [](Voice& a, Voice&) { a.setup.exciter_params.colour = -0.5f; },
		            [](Voice&, Voice& b) { b.setup.exciter_params.timbre = -0.6f; },
		            [](Voice& a, Voice&) { a.setup.exciter_params.shape = 0.7f; },
		            [](Voice&, Voice& b) { b.setup.exciter_params.shape = 0.f; },
		            [](Voice&, Voice& b) { b.setup.resonator_params.colour = 0.6f; },
		            [](Voice&, Voice& b) { b.setup.resonator_params.shape = 0.9f; },
		            [](Voice& a, Voice&) { a.setup.resonator_params.colour = 0.5f; },
		            [](Voice&, Voice& b) { b.setup.ratio = 1.5f; },
		            [](Voice& a, Voice&) { a.setup.ratio = 0.75f; },
		            [](Voice& a, Voice& b) { a.setup.increment = b.setup.increment = increment_of(260.); },
		            [](Voice&, Voice& b) { b.setup.exciter_params.shape = 0.4f; },
		            [](Voice& a, Voice&) { a.setup.exciter = Exciter::PULSED; },
		            [](Voice&, Voice& b) { b.state.retrigger(); },
		        };
		        using Pair = std::pair<Resonator, Resonator>;
		        for (const auto& [first, second] :
		             {Pair{Resonator::STRING, Resonator::BAR}, Pair{Resonator::BELL, Resonator::STRING},
		              Pair{Resonator::STRING, Resonator::STRING}, Pair{Resonator::DRUM, Resonator::BAR}}) {
			        for (const Exciter struck : {Exciter::STRIKE, Exciter::PLUCK}) {
				        for (const Routing routing : {Routing::PARALLEL, Routing::CHAIN}) {
					        Voice a{Exciter::PITCHED_NOISE, first, 220., 0.2f, 0.3f};
					        a.setup.exciter_params.shape = 0.3f;
					        Voice b{struck, second, 220., 0.3f, 0.5f, -0.5f};
					        b.setup.exciter_params.shape = 0.5f;
					        b.state = engine::SourceState::starting(9);
					        b.state.retrigger();
					        for (Voice* v : {&a, &b}) {
						        v->setup.gain = {kTypicalGain, kTypicalGain};
					        }
					        const auto render = [&](Voice kept_a, Voice kept_b, bool forget) {
						        return render_two_with(
						            routing, &kept_a, &kept_b, 64 * 5 * (static_cast<int>(moves.size()) + 1), 64,
						            [&](int done) {
							            const int block = done / 64;
							            if (block > 0 && block % 5 == 0) {
								            // The strike goes again, so there are two feeding as each thing moves
								            kept_b.state.retrigger();
							            }
							            if (block > 5 && block % 5 == 1) {
								            moves[(block / 5) - 1](kept_a, kept_b);
							            }
							            if (forget) {
								            forget_scales(kept_a);
								            forget_scales(kept_b);
							            }
						            },
						            [](const engine::Scratch&, int) {});
					        };
					        const std::vector<double> kept = render(a, b, false);
					        expect(peak(kept)).to_be_greater_than(1e-3);
					        expect(kept == render(a, b, true)).to_be_true();
				        }
			        }
		        }
	        });

	    it(
	        "works nothing out for a strike that's over", _ {
		        // Once it's over it leaves the other exciter as it'd be alone: moving its settings changes nothing
		        for (const Routing routing : {Routing::PARALLEL, Routing::CHAIN}) {
			        Voice a{Exciter::PITCHED_NOISE, Resonator::STRING, 220., 0.2f, 0.3f};
			        Voice b{Exciter::STRIKE, Resonator::BAR, 220., 0.3f, 0.5f};
			        for (Voice* v : {&a, &b}) {
				        v->setup.gain = {kTypicalGain, kTypicalGain};
			        }
			        render_two(routing, &a, &b, 1024);
			        expect(b.state.exciter.position).to_equal(engine::ExciterState::kOver);
			        Voice a_off{a};
			        Voice b_off{b};
			        b_off.setup.exciter_on = false;
			        b.setup.exciter_params.timbre = 0.9f;
			        const std::vector<double> over = render_two(routing, &a, &b, 1024);
			        expect(peak(over)).to_be_greater_than(1e-3);
			        expect(over == render_two(routing, &a_off, &b_off, 1024)).to_be_true();
		        }
	        });

	    it(
	        "doesn't use up an exciter that nothing sounds", _ {
		        // Resonator 1 is a string with no line. Its exciter feeds nothing else when resonator 2 is left out
		        // or off (Parallel), nor when resonator 2 hangs on resonator 1 (Chain), so it waits, as in Pairs
		        const uint32_t start = Voice{Exciter::STRIKE, Resonator::STRING, 220., 0.f, 0.f}.state.exciter.position;
		        for (const Routing routing : {Routing::PARALLEL, Routing::CHAIN}) {
			        Voice alone{Exciter::STRIKE, Resonator::STRING, 220., 0.f, 0.f};
			        alone.setup.line = nullptr;
			        render_two(routing, &alone, nullptr, 256);
			        expect(alone.state.exciter.position).to_equal(start);
			        for (const Resonator second : {Resonator::OFF, Resonator::BAR}) {
				        Voice a{Exciter::STRIKE, Resonator::STRING, 220., 0.f, 0.f};
				        a.setup.line = nullptr;
				        Voice b{Exciter::STRIKE, second, 220., 0.f, 0.5f};
				        b.setup.exciter_on = false;
				        render_two(routing, &a, &b, 256);
				        // In Parallel it feeds a bar, which sounds it
				        const bool waits = routing == Routing::CHAIN || second == Resonator::OFF;
				        expect(a.state.exciter.position == start).to_equal(waits);
			        }
		        }
		        // Exciter 2 in Chain feeds only resonator 1, so it waits too
		        Voice a{Exciter::STRIKE, Resonator::STRING, 220., 0.f, 0.f};
		        a.setup.line = nullptr;
		        a.setup.exciter_on = false;
		        Voice b{Exciter::STRIKE, Resonator::BAR, 220., 0.f, 0.5f};
		        render_two(Routing::CHAIN, &a, &b, 256);
		        expect(b.state.exciter.position).to_equal(start);
	        });

	    context(
	        "physical_chain: resonator 1 sounding through resonator 2", _ {
		it(
		    "feeds resonator 1 into resonator 2", _ {
			    // The body alone, level 1 at 0: it's what resonator 2 renders from the feed, as it would from any
			    // input. The feed is resonator 1's own samples, before its level, times one scale: what it plays
			    // at level 1, with resonator 2 at 0. It's read from the part's scratch with a string as resonator
			    // 2, as the modes write over it
			    for (const Resonator first : {Resonator::STRING, Resonator::BELL}) {
				    constexpr int kBlock = 37;
				    constexpr int kSamples = 8820;
				    const auto play = [&](float level, Voice& body, std::vector<float>& feed) {
					    Voice a{Exciter::PLUCK, first, 220., 0.f, 0.f};
					    a.setup.gain = {kTypicalGain, kTypicalGain};
					    a.setup.level = level;
					    body.setup.level = 1.f - level;
					    return render_two_with(
					        Routing::CHAIN, &a, &body, kSamples, kBlock, [](int) {},
					        [&](const engine::Scratch& scratch, int n) {
						        feed.insert(feed.end(), scratch.blocks[1].begin(), scratch.blocks[1].begin() + n);
					        });
				    };
				    Voice b{Exciter::STRIKE, Resonator::BAR, 220., 0.3f, 0.5f};
				    b.setup.exciter_on = false;
				    Voice body{b};
				    Voice silent{b};
				    silent.setup.resonator = Resonator::STRING;
				    Voice reader{silent};
				    std::vector<float> written_over;
				    std::vector<float> feed;
				    std::vector<float> same_feed;
				    const std::vector<double> out = play(0.f, b, written_over);
				    play(0.f, reader, feed);
				    const std::vector<double> own = play(1.f, silent, same_feed);
				    const engine::ModalCoeffs coeffs = engine::modal_coeffs(
				        Resonator::BAR, deluge::dsp::fixed::analog::ratio_increment(b.setup.increment, 1.f), 0.3f, 0.5f,
				        0.f, 0.f, true);
				    engine::CoefficientCache::Modal modes{};
				    std::ranges::copy(unpack(coeffs.a1), modes.a1);
				    std::ranges::copy(unpack(coeffs.minus_a2), modes.minus_a2);
				    std::ranges::copy(unpack(coeffs.b), modes.b);
				    std::vector<double> want;
				    alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
				    alignas(16) std::array<float, engine::kMaxBlock> samples{};
				    for (size_t done = 0; done < feed.size(); done += kBlock) {
					    const auto n = static_cast<int32_t>(std::min<size_t>(kBlock, feed.size() - done));
					    buffer.fill(0); // add_output() adds
					    samples.fill(0.f);
					    std::copy_n(feed.data() + done, n, samples.data());
					    engine::render_modal(n, samples.data(), samples.data(), 1.f, modes, body.state.resonator.modal);
					    engine::add_output(buffer.data(), n, kFullLevel, samples.data());
					    for (int32_t i = 0; i < n; i++) {
						    want.push_back(buffer[i] * 0x1p-31);
					    }
				    }
				    expect(peak(out)).to_be_greater_than(1e-3);
				    expect(out == want).to_be_true();
				    // The same feed whatever resonator 1's level, and its samples times one scale
				    expect(feed == same_feed).to_be_true();
				    double cross = 0.;
				    double power = 0.;
				    for (size_t i = 0; i < own.size(); i++) {
					    cross += own[i] * feed[i];
					    power += own[i] * own[i];
				    }
				    const double scale = cross / power;
				    double furthest = 0.;
				    for (size_t i = 0; i < own.size(); i++) {
					    furthest = std::max(furthest, std::abs(feed[i] - (scale * own[i])));
				    }
				    expect(peak(own)).to_be_greater_than(1e-3);
				    expect(scale).to_be_greater_than(0.);
				    expect(furthest).to_be_less_than(1e-6 * scale * peak(own));
			    }
		    });

		it(
		    "hears both stages at their levels", _ {
			    // Into a bar, and into a second string, which reads its input on to the next eight
			    for (const Resonator target : {Resonator::BAR, Resonator::STRING}) {
				    const auto play = [&](float first, float second) {
					    Voice a{Exciter::PLUCK, Resonator::STRING, 220., 0.f, 0.f};
					    a.setup.gain = {kTypicalGain, kTypicalGain};
					    a.setup.level = first;
					    Voice b{Exciter::STRIKE, target, 220., 0.3f, 0.5f};
					    b.setup.exciter_on = false;
					    b.setup.level = second;
					    return render_two(Routing::CHAIN, &a, &b, 8820, 37);
				    };
				    const std::vector<double> both = play(1.f, 1.f);
				    const std::vector<double> string = play(1.f, 0.f);
				    const std::vector<double> body = play(0.f, 1.f);
				    expect(peak(string)).to_be_greater_than(1e-3);
				    expect(peak(body)).to_be_greater_than(1e-3);
				    expect(peak(both)).to_be_less_than(0.99);
				    expect(furthest_from_sum(both, string, body)).to_equal(0.);
			    }
		    });

		it(
		    "keeps the body ringing while the string does", _ {
			    // A fully damped drum, struck on its own, has died away well within the second
			    Voice a{Exciter::STRIKE, Resonator::STRING, 220., 0.f, 0.f};
			    a.setup.gain = {kTypicalGain, kTypicalGain};
			    Voice b{Exciter::STRIKE, Resonator::DRUM, 220., 1.f, 0.5f};
			    b.setup.exciter_on = false;
			    render_two(Routing::CHAIN, &a, &b, static_cast<int>(kSampleRate));
			    expect(a.state.resonator.quiet).to_be_false();
			    expect(b.state.resonator.quiet).to_be_false();
			    // And once a damped string has died away and is skipped, the body has nothing more coming in
			    // and dies away too
			    Voice damped{Exciter::STRIKE, Resonator::STRING, 220., 1.f, 0.f};
			    damped.setup.gain = {kTypicalGain, kTypicalGain};
			    Voice drum{Exciter::STRIKE, Resonator::DRUM, 220., 1.f, 0.5f};
			    drum.setup.exciter_on = false;
			    render_two(Routing::CHAIN, &damped, &drum, static_cast<int>(4. * kSampleRate));
			    expect(damped.state.resonator.quiet).to_be_true();
			    expect(drum.state.resonator.quiet).to_be_true();
		    });

		it(
		    "bounds the feed", _ {
			    // A default string plucked at the same pitch as an undamped body, at ratio 1, rings it no louder
			    // than the body's own default strike, however long their two resonances build on each other
			    constexpr int kSamples = 3 * 44100;
			    for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
				    Voice a{Exciter::PLUCK, Resonator::STRING, 220., 0.f, 0.f};
				    a.setup.gain = {kTypicalGain, kTypicalGain};
				    a.setup.level = 0.f;
				    Voice b{Exciter::STRIKE, family, 220., 0.f, 0.5f};
				    b.setup.exciter_on = false;
				    Voice struck{Exciter::STRIKE, family, 220., 0.f, 0.5f};
				    struck.setup.gain = {kTypicalGain, kTypicalGain};
				    const double chained = peak(render_two(Routing::CHAIN, &a, &b, kSamples));
				    const double direct = peak(render_two(Routing::PAIRS, &struck, nullptr, kSamples));
				    expect(chained).to_be_greater_than(1e-3);
				    expect(chained).to_be_less_than(direct);
			    }
		    });

		        it(
		            "follows the OFF rules", _ {
			            // Resonator 1 off: resonator 2 is fed as Parallel feeds it, and only it's heard, where Parallel
			            // also passes exciter 1 out as it is
			            {
				            Voice a{Exciter::STRIKE, Resonator::OFF, 220., 0.f, 0.f, 0.5f};
				            Voice b{Exciter::PLUCK, Resonator::BAR, 330., 0.3f, 0.5f};
				            b.setup.exciter_params.shape = 0.3f;
				            for (Voice* v : {&a, &b}) {
			v->setup.gain = {kTypicalGain, kTypicalGain};
				            }
				            Voice a_parallel{a};
				            Voice b_parallel{b};
				            Voice a_dry{a};
				            const std::vector<double> chain = render_two(Routing::CHAIN, &a, &b, 4410, 37);
				            const std::vector<double> parallel =
				                render_two(Routing::PARALLEL, &a_parallel, &b_parallel, 4410, 37);
				            const std::vector<double> dry = render_two(Routing::PAIRS, &a_dry, nullptr, 4410, 37);
				            expect(peak(chain)).to_be_greater_than(1e-3);
				            expect(peak(dry)).to_be_greater_than(1e-3);
				            expect(furthest_from_sum(parallel, chain, dry)).to_equal(0.);
			            }
			            // Resonator 2 off: only resonator 1 is heard, fed as Parallel feeds it
			            {
		Voice a{Exciter::PLUCK, Resonator::STRING, 220., 0.2f, 0.3f};
		a.setup.exciter_params.shape = 0.3f;
		Voice b{Exciter::NOISE, Resonator::OFF, 330., 0.f, 0.f, 0.f, 0.5f};
		b.state = engine::SourceState::starting(9);
		b.state.retrigger();
		for (Voice* v : {&a, &b}) {
			v->setup.gain = {kTypicalGain, kTypicalGain};
		}
		Voice a_parallel{a};
		Voice b_parallel{b};
		Voice b_dry{b};
		const std::vector<double> chain = render_two(Routing::CHAIN, &a, &b, 4410, 37);
		const std::vector<double> parallel = render_two(Routing::PARALLEL, &a_parallel, &b_parallel, 4410, 37);
		const std::vector<double> dry = render_two(Routing::PAIRS, nullptr, &b_dry, 4410, 37);
		expect(peak(chain)).to_be_greater_than(1e-3);
		expect(peak(dry)).to_be_greater_than(1e-3);
		expect(furthest_from_sum(parallel, chain, dry)).to_equal(0.);
			            }
			            // Both off: the exciters as they are, as Pairs has them
			            {
		Voice a{Exciter::STRIKE, Resonator::OFF, 220., 0.f, 0.f, 0.5f};
		Voice b{Exciter::NOISE, Resonator::OFF, 330., 0.f, 0.f, 0.f, 0.5f};
		b.state = engine::SourceState::starting(9);
		b.state.retrigger();
		for (Voice* v : {&a, &b}) {
			v->setup.gain = {kTypicalGain, kTypicalGain};
		}
		Voice a_pairs{a};
		Voice b_pairs{b};
		const std::vector<double> chain = render_two(Routing::CHAIN, &a, &b, 4410, 37);
		const std::vector<double> pairs = render_two(Routing::PAIRS, &a_pairs, &b_pairs, 4410, 37);
		expect(peak(pairs)).to_be_greater_than(1e-3);
		expect(chain == pairs).to_be_true();
			            }
    });
});

context(
    "physical_twang: twang and pitch drop with a bow", _ {
	    it(
	        "twangs over a bow, then settles once the bow's gone on a while", _ {
		        // A pluck into a string and a strike into a drum, each at the default osc volume, with a bow as loud.
		        // Under a bow far quieter, it twangs as long as it would without
		        for (const Resonator family : {Resonator::STRING, Resonator::DRUM}) {
			        const auto play = [&](float bow_gain) {
				        Voice a{family == Resonator::STRING ? Exciter::PLUCK : Exciter::STRIKE,
				                family,
				                220.,
				                0.1f,
				                0.5f,
				                1.f};
				        a.setup.gain = {kTypicalGain, kTypicalGain};
				        Voice b = bow();
				        b.setup.gain = {bow_gain, bow_gain};
				        return twang_of(Routing::PARALLEL, &a, &b, 1.);
			        };
			        const Twang bowed = play(kTypicalGain);
			        const Twang quiet = play(kTypicalGain / 256.f);
			        const Twang plain = play(0.f);
			        expect(bowed.stretch[bowed.over]).to_be_greater_than(engine::kStretchFloor);
			        expect(settles_at(bowed.stretch)).to_be_less_than(block_at(0.3));
			        expect(bowed.stretch.back()).to_equal(0.f);
			        expect(settles_at(plain.stretch)).to_be_greater_than(block_at(0.05));
			        expect(settles_at(quiet.stretch))
			            .to_be_between(settles_at(plain.stretch) - block_at(0.03),
			                           settles_at(plain.stretch) + block_at(0.03));
		        }
	        });

	    it(
	        "stiffens a string as it's struck, and loosens it as a bow goes on", _ {
		        // A pluck and a pitched tone into a string: as stiff as its shape asks as the pluck comes in, none of
		        // it left 0.3 s on, whatever its shape, and none when the tone stops. Plucked again, it gets all of it
		        // back before the tone loosens it again
		        for (const float shape : {0.f, 1.f}) {
			        for (const Routing routing : {Routing::PARALLEL, Routing::CHAIN}) {
				        Voice a{Exciter::PLUCK, Resonator::STRING, 110., 0.1f, shape};
				        Voice b{Exciter::PITCHED_NOISE, Resonator::STRING, 110., 0.1f, shape};
				        for (Voice* v : {&a, &b}) {
					        v->setup.gain = {kTypicalGain, kTypicalGain};
				        }
				        const float asked = engine::string_stiffness(shape);
				        const auto expect_both = [&](float stiffness) {
					        expect(a.state.coefficients.payload.string.stiffness).to_equal(stiffness);
					        expect(b.state.coefficients.payload.string.stiffness).to_equal(stiffness);
				        };
				        render_two(routing, &a, &b, 128);
				        expect_both(asked);
				        render_two(routing, &a, &b, 13230);
				        expect_both(0.f);
				        a.state.retrigger();
				        b.state.retrigger();
				        float most = 0.f;
				        for (int block = 0; block < 200; block++) {
					        render_two(routing, &a, &b, 128);
					        most = std::max(most, a.state.coefficients.payload.string.stiffness);
				        }
				        expect(most).to_equal(asked);
				        expect_both(0.f);
				        b.setup.gain = {0.f, 0.f};
				        render_two(routing, &a, &b, 11025);
				        expect_both(0.f);
			        }
		        }
	        });

	    it(
	        "takes noise with an envelope for a pluck, whichever exciter it's from", _ {
		        // Each sustained exciter let in through an envelope, at its gain by the time in seconds: how stiff the
		        // string is in the end, as a share of what its shape asks, and how far it was bent
		        struct Played {
			        float stiffness;
			        float bend;
		        };
		        const auto play = [](Exciter exciter, double seconds, auto&& envelope) {
			        Voice voice{exciter, Resonator::STRING, 110., 0.1f, 1.f};
			        float bend = 0.f;
			        voice.render(static_cast<int>(seconds * kSampleRate), 64, 0.f, false, [&](Voice& v, int done) {
				        const float gain = kTypicalGain * static_cast<float>(envelope(done / kSampleRate));
				        v.setup.gain = {gain, gain};
				        bend = std::max(bend, v.state.resonator.stretch);
			        });
			        return Played{voice.state.coefficients.payload.string.stiffness / engine::string_stiffness(1.f),
			                      bend};
		        };
		        for (const Exciter exciter : {Exciter::NOISE, Exciter::PITCHED_NOISE, Exciter::PULSED}) {
			        // Decays by 1/e in 20 ms, and in 50
			        const Played quick = play(exciter, 1., [](double t) { return std::exp(-t / 0.02); });
			        expect(quick.stiffness).to_be_greater_than(0.99f);
			        const Played slower = play(exciter, 1., [](double t) { return std::exp(-t / 0.05); });
			        expect(slower.stiffness).to_be_greater_than(0.8f);
			        // Held: struck to begin with, bowed from there, even if it falls to half first
			        const Played held = play(exciter, 1., [](double) { return 1.; });
			        expect(held.stiffness).to_equal(0.f);
			        const Played sustained =
			            play(exciter, 1., [](double t) { return 0.5 + 0.5 * std::exp(-t / 0.05); });
			        expect(sustained.stiffness).to_equal(0.f);
			        // Let in again and again, 50 ms in every 250, each time afresh
			        const Played again =
			            play(exciter, 2.1, [](double t) { return std::fmod(t, 0.25) < 0.05 ? 1. : 0.; });
			        expect(again.stiffness).to_be_greater_than(0.8f);
		        }
		        expect(play(Exciter::NOISE, 1., [](double t) { return std::exp(-t / 0.05); }).bend)
		            .to_be_greater_than(engine::kStretchFloor);
	        });

	    it(
	        "keeps a drum's pitch drop as it was without a bow", _ {
		        Voice a{Exciter::STRIKE, Resonator::DRUM, 220., 0.3f, 0.5f, 1.f};
		        a.setup.gain = {kTypicalGain, kTypicalGain};
		        Voice b{Exciter::STRIKE, Resonator::OFF, 220., 0.f, 0.f};
		        b.setup.exciter_on = false;
		        Voice alone{a};
		        const std::vector<float> parallel = twang_of(Routing::PARALLEL, &a, &b, 2.).stretch;
		        const std::vector<float> pairs = twang_of(Routing::PAIRS, &alone, nullptr, 2.).stretch;
		        expect(pairs[block_at(0.05)]).to_be_greater_than(engine::kStretchFloor);
		        expect(parallel == pairs).to_be_true();
	        });

	    it(
	        "hardly rises once a loud strike's over a bow", _ {
		        // An undamped drum struck at half scale (Voice's gain), its stretch near twice its depth, where a
		        // block's energy measured at one stretch and the next's at another could feed back
		        Voice a{Exciter::STRIKE, Resonator::DRUM, 220., 0.f, 0.5f, 1.f};
		        Voice b = bow();
		        const Twang twang = twang_of(Routing::PARALLEL, &a, &b, 3.);
		        expect(twang.stretch[twang.over]).to_be_greater_than(0.3f);
		        // The bow itself bends it a little as it comes in
		        expect(worst_rise(twang.stretch, twang.over)).to_be_less_than(1e-4f);
	        });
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
					        const std::array<float, 8> made =
					            unpack(mi::modal_input_coeffs(family, ratios, sine, kStructure, position, bandwidth));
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
						        weights = mi::modal_input_weights(ratios[h], weights, position, 1.f / bandwidth, power,
						                                          struck);
						        plain[h] = sine[h] * weights;
					        }
					        const std::array<float, 8> unmade = unpack(plain);
					        const float makeup = mi::position_makeup(family, ratios, kStructure, position, bandwidth);
					        agrees = agrees && makeup >= 1.f && makeup <= 8.f;
					        for (size_t i = 0; i < 8; i++) {
						        const double want = static_cast<double>(unmade[i]) * makeup;
						        agrees =
						            agrees
						            && std::abs(static_cast<double>(made[i]) - want) <= 1e-6 * std::abs(want) + 1e-30;
					        }
				        }
			        }
		        }
		        expect(agrees).to_be_true();
	        });
    });
});

CPPSPEC_SPEC(physical_routing)
