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
/// @brief The physical engine's part (src/dsp/fixed/osc/physical): what holds whatever the resonator, quiet notes,
/// resonators that have died away left alone, and the coefficient caches.

#include "cppspec.hpp"
#include "physical_support.h"
#include <utility>

namespace {

using namespace physical_spec_support;

/// Eight seconds: a held exciter's level is measured over the last four, once its resonator has built up and over
/// long enough that noise in an undamped one, whose level wanders by the second, averages out
constexpr int kHeldSamples = 352800;

bool same_rendered_state(const Voice& a, const Voice& b) {
	const auto& ae = a.state.exciter;
	const auto& be = b.state.exciter;
	const auto& ar = a.state.resonator;
	const auto& br = b.state.resonator;
	return ae.noise == be.noise && ae.position == be.position && ae.lowpass == be.lowpass
	       && ar.modal.modes == br.modal.modes && ar.modal.previous == br.modal.previous
	       && ar.string.write == br.string.write && ar.string.average == br.string.average && ar.level == br.level
	       && ar.struck == br.struck && ar.quiet == br.quiet && ar.string.comb.primed == br.string.comb.primed
	       && ar.string.comb.left == br.string.comb.left && ar.string.comb.since == br.string.comb.since
	       && ar.string.clean == br.string.clean && ar.stretch == br.stretch && ar.string.window == br.string.window
	       && ar.string.window_squares == br.string.window_squares && ar.string.resum == br.string.resum
	       && ar.string.allpass == br.string.allpass && a.line == b.line;
}

} // namespace

describe physical_part(
    "Physical engine: part", $ {
	    it(
	        "rings for a long time undamped", _ {
		        // Its fundamental at the longest T60 there is, over the family's decay bend (the drum's rings shorter
		        // at every colour); what's measured is the whole sound, whose higher modes and harmonics die sooner (an
		        // undamped string's tone is short of bright, so it mellows)
		        const double longest = expected_t60(0.f);
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.f, 1.f, 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 2.5));
			        const double decay =
			            resonator == Resonator::STRING
			                ? 1.
			                : static_cast<double>(engine::modal_internal::family_bends(resonator, 1.f).decay);
			        expect(t60(out, 0.5, 2.4)).to_be_greater_than(longest / decay * 0.75);
		        }
	        });

	    it(
	        "lets a quiet note ring out as long as a loud one", _ {
		        // Rung 25 dB down from where it was struck: the modes struck 60 dB down, past where a level fixed at
		        // −72 dBFS would have cut them; the string 36 dB down, as far as its 16 bits go
		        const double rung = expected_t60(0.25f) * 25. / 60.;
		        for (const auto [resonator, gain] :
		             {std::pair{Resonator::BAR, 0x1p20f}, std::pair{Resonator::STRING, 0x1p24f}}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.25f, 0.5f, 0.f};
			        voice.render(static_cast<int>(kSampleRate * rung), 128, gain);
			        expect(voice.state.resonator.quiet).to_be_false();
		        }
	        });

	    it(
	        "rings a held note on until it's far below its strike, however quietly struck and however short the blocks",
	        _ {
		        // Held (its gain on) and left to die away in the short blocks the Deluge can render: when it's skipped
		        // as quiet, its last 2048 samples must be at least 80 dB below its strike's peak. A low string in
		        // 32-sample blocks is where a block can fall between its passes, so a level read from that block alone
		        // reads far too low
		        struct Case {
			        Exciter exciter;
			        Resonator resonator;
			        double hz;
		        };
		        double nearest = 1e9; // the least, over every case, of how far below its strike it was cut
		        bool all_quiet = true;
		        for (const Case c :
		             {Case{Exciter::PLUCK, Resonator::STRING, 41.2}, Case{Exciter::PLUCK, Resonator::STRING, 65.4},
		              Case{Exciter::PLUCK, Resonator::STRING, 220.}, Case{Exciter::STRIKE, Resonator::BAR, 65.4},
		              Case{Exciter::STRIKE, Resonator::DRUM, 55.}}) {
			        for (const float gain : {0x1p26f, 0x1p20f}) {
				        Voice voice{c.exciter, c.resonator, c.hz, 0.25f, 0.5f};
				        std::vector<double> out;
				        constexpr int kBlock = 32;
				        const auto limit = static_cast<size_t>(kSampleRate * 30.);
				        while (out.size() < limit && (out.size() < 4096 || !voice.state.resonator.quiet)) {
					        const std::vector<double> block = voice.render(kBlock, kBlock, gain);
					        out.insert(out.end(), block.begin(), block.end());
				        }
				        all_quiet = all_quiet && voice.state.resonator.quiet;
				        double struck = 0.;
				        for (size_t i = 0; i < static_cast<size_t>(kSampleRate / 2); i++) {
					        struck = std::max(struck, std::abs(out[i]));
				        }
				        double last = 0.;
				        for (size_t i = out.size() - 2048; i < out.size(); i++) {
					        last = std::max(last, std::abs(out[i]));
				        }
				        nearest = std::min(nearest, 20. * std::log10(struck / std::max(last, 1e-30)));
			        }
		        }
		        expect(all_quiet).to_be_true();
		        expect(nearest).to_be_greater_than(80.);
	        });

	    it(
	        "measures quiet time by samples rather than block count", _ {
		        // 90 dB down at a string's held level's 2.6 dB a period (part.cpp's kHoldDropPerPeriod): some 70,000
		        // samples at 21.6 Hz, within 1% whatever the blocks
		        bool same = true;
		        for (const int block : {4, 8, 32, 36, 37, 125, 128}) {
			        Voice voice{Exciter::PLUCK, Resonator::STRING, 21.6, 0.1f, 0.f};
			        voice.setup.gain = {0.f, 0.f};
			        voice.state.resonator.level = 1.f;
			        voice.state.resonator.struck = 1.f;
			        voice.render(65536, block, 0.f);
			        same = same && !voice.state.resonator.quiet;
			        voice.render(10240, block, 0.f);
			        same = same && voice.state.resonator.quiet;
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "rings at about the level it's struck at", _ {
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.8f, 0.5f, 0.5f};
			        const double loudest = peak(voice.render(8192));
			        expect(loudest).to_be_between(0.05, 1.);
		        }
	        });

	    it(
	        "does not consume a strike for a string without storage and preserves mix mode", _ {
		        Voice missing{Exciter::STRIKE, Resonator::STRING, 220., 0.1f, 0.f};
		        missing.setup.line = nullptr;
		        const auto noise = missing.state.exciter.noise;
		        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
		        output.fill(1234);
		        auto out = std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(128)};
		        engine::Scratch scratch{};
		        engine::render_part({&missing.setup, nullptr}, engine::Routing::PAIRS, out, engine::Output::ADD,
		                            scratch);
		        bool untouched = missing.state.exciter.position == 0 && missing.state.exciter.noise == noise;
		        untouched = untouched && std::all_of(output.begin(), output.begin() + 128, [](int32_t sample) {
			                    return sample == 1234;
		                    });
		        output.fill(1234);
		        engine::render_part({&missing.setup, nullptr}, engine::Routing::PAIRS, out, engine::Output::REPLACE,
		                            scratch);
		        untouched = untouched && missing.state.exciter.position == 0;
		        untouched = untouched && std::all_of(output.begin(), output.begin() + 128, [](int32_t sample) {
			                    return sample == 0;
		                    });
		        expect(untouched).to_be_true();
	        });

	    it(
	        "cached coefficient renders match forced recomputation after bends and renewed excitation", _ {
		        Voice stringCached{Exciter::STRIKE, Resonator::STRING, 220., 0.1f, 0.f};
		        stringCached.setup.exciter_params.shape = 0.5f;
		        Voice stringRecomputed{stringCached};
		        const auto bend = [](Voice& voice, int done) {
			        if (done >= 512) {
				        voice.setup.increment = increment_of(110.);
			        }
		        };
		        const auto stringOutput = stringCached.render(2048, 32, 0x1p30f, false, bend);
		        const auto stringReference = stringRecomputed.render(2048, 32, 0x1p30f, true, bend);
		        bool same = stringOutput == stringReference && same_rendered_state(stringCached, stringRecomputed);

		        Voice modalCached{Exciter::STRIKE, Resonator::BAR, 220., 0.2f, 0.4f};
		        Voice modalRecomputed{modalCached};
		        const auto familyAndRenewal = [](Voice& voice, int done) {
			        if (done >= 128 && done < 256) {
				        voice.state.exciter.position = engine::ExciterState::kOver;
			        }
			        if (done == 256) {
				        voice.setup.resonator = Resonator::BELL;
				        voice.setup.increment = increment_of(180.);
				        voice.setup.resonator_params.colour = 0.6f;
				        voice.setup.resonator_params.shape = 0.8f;
			        }
			        if (done == 512) {
				        voice.state.exciter.position = 0;
			        }
		        };
		        const auto modalOutput = modalCached.render(1024, 32, 0x1p30f, false, familyAndRenewal);
		        const auto modalReference = modalRecomputed.render(1024, 32, 0x1p30f, true, familyAndRenewal);
		        same = same && modalOutput == modalReference && same_rendered_state(modalCached, modalRecomputed);

		        Voice inputCached{Exciter::NOISE, Resonator::BAR, 220., 0.2f, 0.4f};
		        Voice inputRecomputed{inputCached};
		        const auto inputChanges = [](Voice& voice, int done) {
			        if (done == 128) {
				        voice.setup.exciter_params.shape = 0.6f;
			        }
			        if (done == 256) {
				        voice.setup.exciter_params.colour = 0.5f;
			        }
		        };
		        const auto inputOutput = inputCached.render(512, 32, 0x1p30f, false, inputChanges);
		        const auto inputReference = inputRecomputed.render(512, 32, 0x1p30f, true, inputChanges);
		        same = same && inputOutput == inputReference && same_rendered_state(inputCached, inputRecomputed);
		        expect(same).to_be_true();
	        });

	    it(
	        "reuses static coefficients and skips modal input setup on tails", _ {
		        engine::testing::reset_coefficient_cache_stats();
		        Voice string{Exciter::NOISE, Resonator::STRING, 220., 0.1f, 0.f};
		        string.bowed_at(0x1p30f).render(256, 32);
		        auto stats = engine::testing::coefficient_cache_stats();
		        expect(stats.string_recomputes).to_equal(1u);
		        expect(stats.string_hits).to_equal(7u);

		        engine::testing::reset_coefficient_cache_stats();
		        Voice modal{Exciter::NOISE, Resonator::BAR, 220., 0.1f, 0.5f};
		        modal.render(256, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        expect(stats.modal_recurrence_recomputes).to_equal(1u);
		        expect(stats.modal_recurrence_hits).to_equal(7u);
		        expect(stats.modal_weight_recomputes).to_equal(1u);
		        expect(stats.modal_weight_hits).to_equal(7u);
		        expect(stats.modal_ratio_recomputes).to_equal(1u);

		        Voice tail{Exciter::STRIKE, Resonator::BAR, 220., 0.1f, 0.5f};
		        tail.render(128, 128);
		        tail.state.exciter.position = engine::ExciterState::kOver;
		        engine::testing::reset_coefficient_cache_stats();
		        tail.render(256, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        expect(stats.modal_weight_recomputes).to_equal(0u);
		        expect(stats.modal_weight_hits).to_equal(0u);
	        });

	    it(
	        "invalidates exact string, modal recurrence and modal input keys independently", _ {
		        engine::testing::reset_coefficient_cache_stats();
		        // Struck, as noise would loosen it whatever its shape, and too quietly to bend
		        Voice string{Exciter::STRIKE, Resonator::STRING, 220., 0.1f, 0.f};
		        string.render(96, 32, kQuietGain);
		        string.setup.resonator_params.colour = 0.4f;
		        string.render(32, 32, kQuietGain);
		        string.setup.resonator_params.shape = 0.7f;                                // its stiffness
		        string.state.resonator.since_settled = engine::ResonatorState::kSettleNow; // due to move
		        string.render(32, 32, kQuietGain);
		        string.setup.increment = increment_of(110.);
		        string.render(32, 32, kQuietGain);
		        auto stats = engine::testing::coefficient_cache_stats();
		        expect(stats.string_recomputes).to_equal(4u);
		        expect(stats.string_hits).to_equal(2u);

		        engine::testing::reset_coefficient_cache_stats();
		        Voice modal{Exciter::NOISE, Resonator::BAR, 220., 0.1f, 0.5f};
		        modal.render(32, 32);
		        modal.setup.exciter_params.shape = 0.6f;
		        modal.render(32, 32);
		        modal.setup.exciter_params.colour = 0.5f;
		        modal.render(32, 32);
		        modal.setup.resonator_params.colour = 0.4f;
		        modal.render(32, 32);
		        modal.setup.resonator_params.shape = 0.7f;
		        modal.render(32, 32);
		        modal.setup.increment = increment_of(330.);
		        modal.render(32, 32);
		        modal.setup.resonator = Resonator::BELL;
		        modal.render(32, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        // The ratios only for the first block, the structure and the family: not the damping or the pitch
		        expect(stats.modal_recurrence_recomputes).to_equal(5u);
		        expect(stats.modal_recurrence_hits).to_equal(2u);
		        // The weights go by the position, not by what strikes them: the exciter's colour moves none
		        expect(stats.modal_weight_recomputes).to_equal(6u);
		        expect(stats.modal_ratio_recomputes).to_equal(3u);
	        });

	    it(
	        "leaves a resonator that's died away alone until it's struck again", _ {
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        Voice voice{Exciter::STRIKE, resonator, 440., 1.f, 0.5f, 0.5f};
			        // Fully damped, three of its T60s: long gone, a bell's hum, which rings on longest, too
			        voice.render(static_cast<int>(kSampleRate * 3. * expected_t60(1.f)));
			        expect(voice.state.resonator.quiet).to_be_true();
			        expect(peak(voice.render(1024))).to_equal(0.);
			        voice.state.retrigger();
			        expect(peak(voice.render(1024))).to_be_greater_than(0.01);
		        }
	        });

	    it(
	        "keys the modes' ratios on the held structure, and the decay slope follows them through the cache", _ {
		        engine::testing::reset_coefficient_cache_stats();
		        // Structure -0.5 and -0.3 both hold to 0, so neither the ratios nor the recurrence are worked out again
		        Voice drum{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, -0.5f};
		        drum.bowed_at(0x1p30f).render(32, 32);
		        drum.setup.resonator_params.shape = -0.3f;
		        drum.render(32, 32);
		        auto stats = engine::testing::coefficient_cache_stats();
		        expect(stats.modal_ratio_recomputes).to_equal(1u);
		        expect(stats.modal_recurrence_recomputes).to_equal(1u);
		        // Moving the structure does move the bends, and the slope with them: the cached decays are the
		        // ones worked out fresh for it
		        drum.setup.resonator_params.shape = 1.f;
		        drum.render(32, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        expect(stats.modal_ratio_recomputes).to_equal(2u);
		        const engine::ModalCoeffs fresh =
		            engine::modal_coeffs(Resonator::DRUM, drum.setup.increment, 0.1f, 1.f, 0.f, false);
		        const std::array<float, 8> want = unpack(fresh.minus_a2);
		        const auto& saved = drum.state.coefficients.payload.modal;
		        for (size_t i = 0; i < 8; i++) {
			        expect(static_cast<double>(saved.minus_a2[i])).to_be_between(want[i] - 1e-6, want[i] + 1e-6);
		        }
		        // A pitch change redoes the recurrence but neither the ratios nor the factors
		        drum.setup.increment += drum.setup.increment >> 3;
		        drum.render(32, 32);
		        expect(engine::testing::coefficient_cache_stats().modal_ratio_recomputes).to_equal(2u);
	        });

	    it(
	        "brings periodic and pulse exciters into a tuned resonator about as loud as noise", _ {
		        // A periodic exciter builds up in a resonator at its pitch by 1/(1 − g) a period, noise by
		        // 1/√(1 − g²): the sustain make-up takes the difference out. A pulse train's flipped signs keep each
		        // period from lining up with the last, so it builds up less: the make-up takes that in too. Each at
		        // u = 0, 0.5 and 1 on its single bar, against noise at timbre 0
		        for (const auto& [resonator, shape] :
		             {std::pair{Resonator::STRING, 0.f}, std::pair{Resonator::BAR, 0.5f},
		              std::pair{Resonator::DRUM, 0.5f}}) {
			        for (const double hz : {55., 220., 880.}) {
				        for (const float damping : {0.f, 0.25f, 1.f}) {
					        const auto held = [&](Exciter exciter, float timbre) {
						        Voice voice{exciter, resonator, hz, damping, shape, timbre};
						        const std::vector<double> out = voice.render(kHeldSamples);
						        return rms(std::span{out}.subspan(kHeldSamples / 2));
					        };
					        const double noise = held(Exciter::NOISE, 0.f);
					        for (const Exciter exciter : {Exciter::PITCHED_NOISE, Exciter::PULSED}) {
						        for (const float u : {0.f, 0.5f, 1.f}) {
							        const double db = 20. * std::log10(held(exciter, (2.f * u) - 1.f) / noise);
							        if (std::getenv("DELUGE_PRINT_GRID") != nullptr) {
								        std::printf("grid %s %s %g Hz damping %g u %g: %+.2f dB\n",
								                    resonator == Resonator::STRING ? "string"
								                    : resonator == Resonator::BAR  ? "bar"
								                                                   : "drum",
								                    exciter == Exciter::PITCHED_NOISE ? "pitched" : "pulsed", hz,
								                    static_cast<double>(damping), static_cast<double>(u), db);
							        }
							        // A level map to tune by ear: the 4-step pitched tone puts nearly all its power in
							        // the first harmonic or two, which a bar takes in whole (+8 to +10 dB), and fully
							        // flipped pulses sit down to about −14.5 dB
							        expect(db).to_be_between(-15., 10.);
						        }
					        }
				        }
			        }
		        }
	        });

	    it(
	        "holds an undamped string driven by a periodic exciter below clipping", _ {
		        constexpr int kSamples = 441000;
		        const auto over = [](const std::vector<double>& out) {
			        return static_cast<double>(std::ranges::count_if(out, [](double x) { return std::abs(x) > 0.99; }));
		        };
		        // How often an undamped string clips hangs on its random drive's luck, so each count is summed over
		        // five seeds
		        constexpr std::array<uint32_t, 5> kSeeds{1, 17, 33, 49, 65};
		        const auto rendered = [](Exciter exciter, double hz, float timbre, uint32_t seed) {
			        Voice voice{exciter, Resonator::STRING, hz, 0.f, 0.f, timbre};
			        voice.state = engine::SourceState::starting(seed);
			        voice.state.retrigger();
			        return voice.render(kSamples);
		        };
		        for (const Exciter exciter : {Exciter::PITCHED_NOISE, Exciter::PULSED}) {
			        for (const double hz : {220., 880.}) {
				        // Noise into the same string clips some too: a pulse train with its signs flipped drives it
				        // much as noise does, so it may clip as much as noise, or 0.1 % of samples if that's more
				        double noise = 0.;
				        for (const uint32_t seed : kSeeds) {
					        noise += over(rendered(Exciter::NOISE, hz, 0.f, seed));
				        }
				        const double allowed = std::max(0.001 * kSamples * kSeeds.size(), noise);
				        // A pulse train with all its signs flipped at random (u = 1) clips an undamped string more than
				        // noise does, kept so for its level (part.cpp's kPulseNoisyMakeup): it's left out here
				        const std::vector<float> settings = exciter == Exciter::PULSED
				                                                ? std::vector<float>{0.f, 0.5f}
				                                                : std::vector<float>{0.f, 0.5f, 1.f};
				        for (const float u : settings) {
					        double loud = 0.;
					        double loudest = 0.;
					        for (const uint32_t seed : kSeeds) {
						        const std::vector<double> out = rendered(exciter, hz, (2.f * u) - 1.f, seed);
						        loud += over(out);
						        loudest = std::max(loudest, peak(out));
					        }
					        if (std::getenv("DELUGE_PRINT_GRID") != nullptr) {
						        std::printf("clip %s %g Hz u %g: peak %.3f, %.0f over 0.99 (allowed %.0f)\n",
						                    exciter == Exciter::PITCHED_NOISE ? "pitched" : "pulsed", hz,
						                    static_cast<double>(u), loudest, loud, allowed);
					        }
					        expect(loudest).to_be_greater_than(1e-3);
					        expect(loud).to_be_less_than(allowed + 0.5);
				        }
			        }
		        }
	        });

	    context(
	        "physical_level: a resonator's output level", _ {
		        it(
		            "scales a resonator by its level", _ {
			            // At the typical gain, so neither render saturates; its peak, its quiet and its stretch are
			            // measured on the resonator's own samples, so both ring on alike
			            for (const Resonator resonator : {Resonator::STRING, Resonator::BAR}) {
				            Voice full{Exciter::STRIKE, resonator, 220., 0.25f, 0.5f};
				            Voice half{Exciter::STRIKE, resonator, 220., 0.25f, 0.5f};
				            full.setup.level = 1.f;
				            half.setup.level = 0.5f;
				            const std::vector<double> a = full.render(4410, 128, kTypicalGain);
				            const std::vector<double> b = half.render(4410, 128, kTypicalGain);
				            double furthest = 0.;
				            for (size_t i = 0; i < a.size(); i++) {
					            furthest = std::max(furthest, std::abs(b[i] - (a[i] * 0.5)));
				            }
				            expect(peak(a)).to_be_between(1e-3, 0.99);
				            expect(furthest <= 0x1p-31).to_be_true();
			            }
		            });

		        it(
		            "keeps ringing while its level is 0", _ {
			            Voice voice{Exciter::STRIKE, Resonator::BAR, 220., 0.25f, 0.5f};
			            voice.setup.level = 0.f;
			            const std::vector<double> silent = voice.render(2205);
			            voice.setup.level = 1.f;
			            const std::vector<double> heard = voice.render(2205);
			            expect(peak(silent)).to_equal(0.);
			            expect(peak(heard)).to_be_greater_than(1e-3);
			            expect(voice.state.resonator.quiet).to_be_false();
		            });

		        it(
		            "starts a strike at the level set while it was skipped", _ {
			            // One rings a block at level 1 and the other at 0.25; then each is skipped, quiet with nothing
			            // coming in or a string with no line, at 0.25. Struck again, the first's first block is at 0.25
			            // all through, as the other's is
			            struct Case {
				            Resonator resonator;
				            bool lineless;
			            };
			            for (const Case c : {Case{Resonator::BAR, false}, Case{Resonator::STRING, false},
			                                 Case{Resonator::STRING, true}}) {
				            Voice voice{Exciter::STRIKE, c.resonator, 220., 1.f, 0.5f};
				            Voice reference{voice};
				            reference.setup.level = 0.25f;
				            for (Voice* v : {&voice, &reference}) {
					            v->render(128, 128, 0.f); // nothing coming in: it's quiet after
					            v->setup.level = 0.25f;
					            if (c.lineless) {
						            v->setup.line = nullptr;
					            }
					            v->render(256, 128, 0.f);
					            expect(v->state.resonator.quiet || c.lineless).to_be_true();
					            v->setup.line = v->line.data() + engine::kStringFront;
					            v->state.retrigger();
				            }
				            const std::vector<double> struck = voice.render(128, 128, kTypicalGain);
				            const std::vector<double> want = reference.render(128, 128, kTypicalGain);
				            expect(peak(want)).to_be_greater_than(1e-4);
				            expect(struck == want).to_be_true();
			            }
		            });

		        it(
		            "ramps the level with no step at block edges", _ {
			            // The reference rings on at level 1; the other's level falls 1 → 0 over 40 blocks, each block's
			            // four samples at a time stepping from the last block's level to its own (common.h's
			            // OutputLevel). A bell through the modes; a string through the eight-wide loop and, above 4.9
			            // kHz, the four-wide one, in blocks of 17 that end partway through an eight; and a string whose
			            // pitch rises 1.5% a block, so its taps glide in runs (part.cpp's plan_glide()) that each take
			            // up the level where they start. Both voices glide alike: only their levels differ
			            struct Case {
				            Resonator resonator;
				            double hz;
				            int block;
				            bool glides;
				            int lead; ///< Samples rung at level 1 first: a high string dies away soonest
			            };
			            constexpr int kBlocks = 40;
			            const auto target = [](int block) {
				            return 1.f - (static_cast<float>(block + 1) / static_cast<float>(kBlocks));
			            };
			            for (const Case c : {Case{Resonator::BELL, 220., 17, false, 4410},
			                                 Case{Resonator::STRING, 220., 17, false, 4410},
			                                 Case{Resonator::STRING, 6000., 17, false, 256},
			                                 Case{Resonator::STRING, 220., 125, true, 4410}}) {
				            Voice voice{Exciter::STRIKE, c.resonator, c.hz, 0.f, 0.5f};
				            voice.setup.level = 1.f;
				            voice.render(c.lead, 128, kTypicalGain);
				            Voice reference{voice};
				            const auto retune = [&](Voice& v, int done) {
					            if (c.glides) {
						            v.setup.increment = increment_of(c.hz * std::pow(1.015, (done / c.block) + 1));
					            }
				            };
				            const std::vector<double> ref =
				                reference.render(c.block * kBlocks, c.block, kTypicalGain, false, retune);
				            const std::vector<double> out =
				                voice.render(c.block * kBlocks, c.block, kTypicalGain, false, [&](Voice& v, int done) {
					                retune(v, done);
					                v.setup.level = target(done / c.block);
				                });
				            bool within = true;
				            for (int i = 0; i < c.block * kBlocks; i++) {
					            const int block = i / c.block;
					            const double from = block == 0 ? 1. : static_cast<double>(target(block - 1));
					            const double to = static_cast<double>(target(block));
					            const double step = (to - from) / static_cast<double>((c.block + 3) / 4);
					            const double level = from + (step * static_cast<double>(((i % c.block) / 4) + 1));
					            const auto j = static_cast<size_t>(i);
					            within = within
					                     && std::abs(out[j] - (ref[j] * level))
					                            <= (2. * 0x1p-31) + (1e-6 * std::abs(ref[j]));
				            }
				            expect(peak(ref)).to_be_between(1e-3, 0.99);
				            expect(within).to_be_true();
			            }
		            });
	        });

	    it(
	        "lets a resonator's upper modes go only once they can't be heard", _ {
		        constexpr int kBlock = 128;
		        const auto upper_gone = [](const Voice& v) { return engine::upper_at_rest(v.state.resonator.modal); };
		        for (const Resonator resonator :
		             {Resonator::BAR, Resonator::BELL}) { // (a drum's last as long as its lower)
			        for (const float damping : {0.f, 0.6f}) {
				        Voice voice{Exciter::STRIKE, resonator, 220., damping, 0.5f};
				        voice.render(kBlock * 16);
				        expect(upper_gone(voice)).to_be_false();
				        engine::ModalState before{};
				        for (int block = 0; block < 6000 && !upper_gone(voice); block++) {
					        before = voice.state.resonator.modal;
					        voice.render(kBlock, kBlock);
				        }
				        expect(upper_gone(voice)).to_be_true();
				        // They'd have rung on from the block before: on their own, for a quarter second
				        for (size_t m = 0; m < 4; m++) {
					        before.modes[m] = before.previous[m] = 0.f;
				        }
				        float loudest = 0.f;
				        for (int block = 0; block < 86; block++) {
					        alignas(16) std::array<float, engine::kMaxBlock> samples{};
					        engine::render_modal<true, true>(kBlock, samples.data(), samples.data(), 1.f,
					                                         voice.state.coefficients.payload.modal, before);
					        for (int i = 0; i < kBlock; i++) {
						        loudest = std::max(loudest, std::abs(samples[i]));
					        }
				        }
				        expect(loudest).to_be_greater_than(0.f);
				        expect(loudest).to_be_less_than(5e-5f * voice.state.resonator.level); // 86 dB under
			        }
		        }
	        });

	    it(
	        "lets the average of what went into a string go only once it can't be heard", _ {
		        constexpr int kBlock = 128;
		        const auto gone = [](const Voice& v) {
			        return std::ranges::all_of(v.state.resonator.string.average, [](float x) { return x == 0.f; });
		        };
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        for (const float damping : {0.f, 0.6f}) {
				        Voice voice{exciter, Resonator::STRING, 220., damping, 0.3f};
				        voice.render(kBlock);
				        expect(gone(voice)).to_be_false();
				        std::array<float, 4> average{};
				        for (int block = 0; block < 2000 && !gone(voice); block++) {
					        average = voice.state.resonator.string.average;
					        voice.render(kBlock, kBlock);
				        }
				        expect(gone(voice)).to_be_true();
				        // The string from here with nothing coming in, its average as it was and gone
				        const engine::StringCoeffs& coeffs = voice.state.coefficients.payload.string.coeffs;
				        const auto ring = [&](const std::array<float, 4>& with) {
					        Voice string{voice};
					        string.state.resonator.string.average = with;
					        std::vector<double> out;
					        for (int block = 0; block < 86; block++) {
						        alignas(16) std::array<float, engine::kMaxBlock> silence{};
						        alignas(16) std::array<int32_t, engine::kMaxBlock> samples{};
						        engine::render_string_wide<false>(samples.data(), kBlock, kFullLevel, silence.data(),
						                                          1.f, coeffs, coeffs, string.setup.line,
						                                          string.state.resonator.string);
						        for (int i = 0; i < kBlock; i++) {
							        out.push_back(samples[i] * 0x1p-31);
						        }
					        }
					        return out;
				        };
				        const std::vector<double> kept = ring(average);
				        const std::vector<double> dropped = ring({});
				        double furthest = 0.;
				        for (size_t i = 0; i < kept.size(); i++) {
					        furthest = std::max(furthest, std::abs(kept[i] - dropped[i]));
				        }
				        expect(peak(kept)).to_be_greater_than(1e-3);
				        expect(furthest).to_be_greater_than(0.);
				        expect(furthest).to_be_less_than(5e-5 * peak(kept)); // 86 dB under
			        }
		        }
	        });
    });

CPPSPEC_SPEC(physical_part)
