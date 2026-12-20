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
/// @brief The physical engine's mode resonators (src/dsp/fixed/osc/physical): bars, bells and drums with their
/// modes where their structure puts them, decaying, struck and stretched as asked.

#include "cppspec.hpp"
#include "physical_support.h"
#include <utility>

namespace {

using namespace physical_spec_support;

} // namespace

describe physical_modal(
    "Physical engine: modes", $ {
	    it(
	        "tunes a bar from a free bar's modes to a marimba's", _ {
		        Voice free_bar{Exciter::STRIKE, Resonator::BAR, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> f = free_bar.render(16384);
		        expect(level_at(f, 220. * 2.756) / level_at(f, 220. * 4.)).to_be_greater_than(10.);
		        Voice marimba{Exciter::STRIKE, Resonator::BAR, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> m = marimba.render(16384);
		        expect(level_at(m, 220. * 4.) / level_at(m, 220. * 2.756)).to_be_greater_than(10.);
	        });

	    it(
	        "tunes a bell from a minor-third church bell's modes to a major-third one's", _ {
		        // The minor thirteenth, 3.2, retuned to a major one
		        Voice bell{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> b = bell.render(16384);
		        expect(level_at(b, 220. * 3.2) / level_at(b, 220. * 10. / 3.)).to_be_greater_than(10.);
		        Voice major{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> m = major.render(16384);
		        expect(level_at(m, 220. * 10. / 3.) / level_at(m, 220. * 3.2)).to_be_greater_than(10.);
	        });

	    it(
	        "tunes a drum from a membrane's modes to a timpani's", _ {
		        // Driven by noise, which leaves it at its pitch: a strike or pluck stretches it sharp (kPitchDrop)
		        Voice membrane{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> d = membrane.render(16384);
		        // The membrane's steep tilt (damping slope 8: its second mode dies about 6 times as fast as its first)
		        // leaves that mode about 8 times what's between the modes over the window, not 10
		        expect(level_at(d, 220. * 1.594) / level_at(d, 330.)).to_be_greater_than(5.);
		        Voice timpani{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> t = timpani.render(16384);
		        expect(level_at(t, 330.) / level_at(t, 220. * 1.594)).to_be_greater_than(10.);
	        });

	    it(
	        "takes out a bell's modes that have a node where it's struck", _ {
		        Voice off{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> o = off.render(16384);
		        Voice middle{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        middle.setup.exciter_params.shape = 1.f; // position 0.5: the mode at ratio 2 has a node there
		        const std::vector<double> m = middle.render(16384);
		        const double before = level_at(o, 440.) / level_at(o, 220.);
		        const double after = level_at(m, 440.) / level_at(m, 220.);
		        expect(after / before).to_be_less_than(0.1);
	        });

	    it(
	        "keeps a struck mode resonator about as loud wherever it's struck, the knob's first step too", _ {
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK, Exciter::NOISE}) {
				        for (const float timbre : {-1.f, 1.f}) {
					        Voice off{exciter, family, 220.5, 0.5f, 0.5f, timbre};
					        const double reference = rms(off.render(8192));
					        for (const float shape : {0.02f, 0.1f, 0.5f, 1.f}) {
						        Voice voice{exciter, family, 220.5, 0.5f, 0.5f, timbre};
						        voice.setup.exciter_params.shape = shape;
						        expect(rms(voice.render(8192)) / reference).to_be_between(0.5, 2.);
					        }
				        }
			        }
		        }
	        });

	    it(
	        "lets a drum's upper modes die away far sooner than its fundamental", _ {
		        // A mode's decay per sample is −log r, and minus_a2 = −r². The timpani's top mode is at 3.29, so its
		        // slope of 1.5 has it die away 4.4 times as fast
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        for (const float structure : {0.f, 1.f}) {
			        const engine::ModalCoeffs coeffs =
			            engine::modal_coeffs<false>(Resonator::DRUM, increment, 0.5f, structure, 0.f, 0.f);
			        std::array<float, 8> minus_r2{};
			        Argon<float> low = coeffs.minus_a2[0];
			        Argon<float> high = coeffs.minus_a2[1];
			        low.StoreTo(&minus_r2[0]);
			        high.StoreTo(&minus_r2[4]);
			        const double fundamental = -std::log(-static_cast<double>(minus_r2[0]));
			        const double top = -std::log(-static_cast<double>(minus_r2[7]));
			        expect(top / fundamental).to_be_greater_than(4.);
		        }
	        });

	    it(
	        "lets a church bell's upper modes die away soon, and a major bell's ring on", _ {
		        // Each end's slope: how much faster a mode decays per unit of its ratio above the fundamental, from two
		        // modes' decays (−log r, minus_a2 = −r²). The church bell's fundamental is its second mode, under its
		        // hum
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        const auto slope = [&](float structure, size_t fundamental, size_t upper, double ratio) {
			        const engine::ModalCoeffs coeffs =
			            engine::modal_coeffs<false>(Resonator::BELL, increment, 0.5f, structure, 0.f, 0.f);
			        std::array<float, 8> minus_r2{};
			        Argon<float> low = coeffs.minus_a2[0];
			        Argon<float> high = coeffs.minus_a2[1];
			        low.StoreTo(&minus_r2[0]);
			        high.StoreTo(&minus_r2[4]);
			        const double base = -std::log(-static_cast<double>(minus_r2[fundamental]));
			        const double top = -std::log(-static_cast<double>(minus_r2[upper]));
			        return ((top / base) - 1.) / (ratio - 1.);
		        };
		        expect(slope(0.f, 1, 6, 3.2)).to_be_greater_than(1.);
		        expect(slope(1.f, 1, 7, 8.2)).to_be_between(0.25, 0.35);
	        });

	    it(
	        "bends every mode at once, evenly in pitch, to its family's other end", _ {
		        const auto ratios_at = [](Resonator family, float structure) {
			        const std::array<Argon<float>, 2> r = engine::modal_internal::modal_ratios(family, structure);
			        std::array<float, 8> out{};
			        Argon<float> low = r[0];
			        Argon<float> high = r[1];
			        low.StoreTo(&out[0]);
			        high.StoreTo(&out[4]);
			        return out;
		        };
		        bool even = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        const std::array<float, 8> from = ratios_at(family, 0.f);
			        const std::array<float, 8> half = ratios_at(family, 0.5f);
			        const std::array<float, 8> to = ratios_at(family, 1.f);
			        for (size_t m = 0; m < 8; m++) {
				        // Structure 0 is the family's table, as it is
				        even = even && from[m] == engine::modal_internal::family_of(family).ratios[m];
				        // Halfway in structure is halfway in pitch, within a cent
				        const double middle = std::sqrt(static_cast<double>(from[m]) * static_cast<double>(to[m]));
				        even = even && std::abs(1200. * std::log2(static_cast<double>(half[m]) / middle)) < 1.;
			        }
		        }
		        expect(even).to_be_true();
		        // The ends it's bent to: a marimba's 1 : 4 : 10, and a timpani's (1,1) mode at 1.5
		        const std::array<float, 8> marimba = ratios_at(Resonator::BAR, 1.f);
		        expect(static_cast<double>(marimba[1])).to_be_between(3.99, 4.01);
		        expect(static_cast<double>(marimba[2])).to_be_between(9.9, 10.1);
		        const std::array<float, 8> timpani = ratios_at(Resonator::DRUM, 1.f);
		        expect(static_cast<double>(timpani[0])).to_equal(1.);
		        expect(static_cast<double>(timpani[1])).to_be_between(1.499, 1.501);
		        // And they never pass each other
		        bool ordered = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (int32_t step = 0; step <= 20; step++) {
				        const std::array<float, 8> r = ratios_at(family, static_cast<float>(step) / 20.f);
				        for (size_t m = 1; m < 8; m++) {
					        ordered = ordered && r[m] > r[m - 1];
				        }
			        }
		        }
		        expect(ordered).to_be_true();
	        });

	    it(
	        "lets every mode die away at every structure", _ {
		        // a2 = r², under 1 for a mode that decays (0 for one too high to hear)
		        constexpr auto increment = static_cast<uint32_t>(110. / 44100. * 4294967296.);
		        bool decays = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const float damping : {1e-12f, 0.5f, 1.f}) {
				        for (int32_t step = 0; step <= 20; step++) {
					        const engine::ModalCoeffs coeffs = engine::modal_coeffs<false>(
					            family, increment, damping, static_cast<float>(step) / 20.f, 0.f, 0.f);
					        std::array<float, 8> minus_r2{};
					        Argon<float> low = coeffs.minus_a2[0];
					        Argon<float> high = coeffs.minus_a2[1];
					        low.StoreTo(&minus_r2[0]);
					        high.StoreTo(&minus_r2[4]);
					        for (const float m : minus_r2) {
						        decays = decays && m > -1.f && m <= 0.f;
					        }
				        }
			        }
		        }
		        expect(decays).to_be_true();
	        });

	    it(
	        "strikes its modes at about the level of its exciter, as the string is", _ {
		        // A gain small enough that nothing clips: a full-scale waveform at it would peak at it
		        constexpr float gain = 0x1p22f;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const Exciter exciter : {Exciter::PLUCK, Exciter::STRIKE, Exciter::NOISE}) {
				        for (const double hz : {110., 440.}) {
					        Voice voice{exciter, family, hz, 0.5f, 0.f};
					        const double loudest = peak(voice.render(44100, 128, gain)) / (gain * 0x1p-31);
					        expect(loudest).to_be_between(0.02, 3.);
				        }
			        }
		        }
	        });

	    it(
	        "stretches a struck drum sharp as it's struck and lets it sag back to its pitch as it dies away", _ {
		        const uint32_t base = increment_of(220.);
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        Voice voice{exciter, Resonator::DRUM, 220., 0.3f, 0.f};
			        std::vector<uint32_t> used; // each block's, read as the next starts
			        voice.render(44100, 128, kTypicalGain, false, [&](Voice& v, int done) {
				        if (done > 0) {
					        used.push_back(v.state.coefficients.payload.modal.increment);
				        }
			        });
			        // Its energy is measured as each block ends, so it's sharpest a block or two after the strike. How
			        // far depends on how much went in: a strike at timbre 0 is the reference (kPitchDrop), a pluck at
			        // this pitch puts in less
			        const auto sharpest = std::max_element(used.begin(), used.begin() + 4);
			        expect(static_cast<double>(*sharpest) / base)
			            .to_be_greater_than(exciter == Exciter::STRIKE ? 1.05 : 1.01);
			        expect(static_cast<double>(used.back()) / base).to_be_less_than(1.001);
			        bool sagging = true; // never back up once it's at its sharpest
			        for (auto b = static_cast<size_t>(sharpest - used.begin()) + 1; b < used.size(); b++) {
				        sagging = sagging && used[b] <= used[b - 1];
			        }
			        expect(sagging).to_be_true();
		        }
	        });

	    it(
	        "lets a struck drum's pitch fall smoothly once it's struck, not hold and then drop", _ {
		        // Every block after the strike or pluck is over, while it's more than a cent sharp: lower than the one
		        // before
		        const std::array<std::pair<Exciter, float>, 3> hits{
		            {{Exciter::STRIKE, 0.f}, {Exciter::STRIKE, 1.f}, {Exciter::PLUCK, 0.f}}};
		        for (const auto [exciter, hardness] : hits) {
			        Voice voice{exciter, Resonator::DRUM, 130.81, 0.3f, 0.f, hardness};
			        std::vector<float> stretches; // each block's, once the hit's over
			        voice.render(22016, 128, kTypicalGain, false, [&](Voice& v, int done) {
				        if (done > 0 && v.state.exciter.position == engine::ExciterState::kOver) {
					        stretches.push_back(v.state.resonator.stretch);
				        }
			        });
			        bool falling = true;
			        for (size_t b = 1; b < stretches.size(); b++) {
				        if (stretches[b - 1] >= 0.000578f) {
					        falling = falling && stretches[b] < stretches[b - 1];
				        }
			        }
			        expect(falling).to_be_true();
			        expect(stretches.size()).to_be_greater_than(100u);
		        }
	        });

	    it(
	        "bends a drum further the more it's struck with, however it gets there", _ {
		        // Its sharpest over the strike's first blocks
		        const auto sharpest = [](float hardness, float gain, double hz) {
			        Voice voice{Exciter::STRIKE, Resonator::DRUM, hz, 0.3f, 0.f, hardness};
			        float most = 0.f;
			        voice.render(128 * 8, 128, gain, false,
			                     [&](Voice& v, int) { most = std::max(most, v.state.resonator.stretch); });
			        return static_cast<double>(most);
		        };
		        // Louder (osc volume, say) or harder (velocity to hardness): each bends it further
		        expect(sharpest(0.f, kTypicalGain * 2.f, 130.81))
		            .to_be_greater_than(1.3 * sharpest(0.f, kTypicalGain, 130.81));
		        expect(sharpest(1.f, kTypicalGain, 130.81))
		            .to_be_greater_than(1.3 * sharpest(-1.f, kTypicalGain, 130.81));
		        // But never past twice its depth, however hard
		        expect(sharpest(1.f, kTypicalGain * 64.f, 130.81)).to_be_less_than(2.0001 * 0.12);
		        // And the same strike bends it about as far whatever the note
		        const double low = sharpest(0.f, kTypicalGain, 65.41);
		        const double high = sharpest(0.f, kTypicalGain, 261.63);
		        expect(high / low).to_be_between(0.7, 1.4);
	        });

	    it(
	        "keeps a bar, a bell and a noise-driven drum at their pitch", _ {
		        const std::array<std::pair<Exciter, Resonator>, 3> sounds{{{Exciter::STRIKE, Resonator::BAR},
		                                                                   {Exciter::STRIKE, Resonator::BELL},
		                                                                   {Exciter::NOISE, Resonator::DRUM}}};
		        for (const auto [exciter, family] : sounds) {
			        Voice voice{exciter, family, 220., 0.3f, 0.f};
			        std::vector<uint32_t> used; // each block's, read as the next starts
			        voice.render(8192, 128, 0x1p22f, false, [&](Voice& v, int done) {
				        if (done > 0) {
					        used.push_back(v.state.coefficients.payload.modal.increment);
				        }
			        });
			        expect(std::all_of(used.begin(), used.end(), [&](uint32_t i) {
				        return i == used.front();
			        })).to_be_true();
		        }
	        });

	    it(
	        "strikes its modes louder the harder it strikes, as it does the string", _ {
		        constexpr float gain = 0x1p22f; // small enough that nothing clips
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const double hz : {55., 220., 880.}) {
				        Voice soft{Exciter::STRIKE, family, hz, 0.5f, 0.f, -1.f};
				        Voice hard{Exciter::STRIKE, family, hz, 0.5f, 0.f, 1.f};
				        const double soft_peak = peak(soft.render(44100, 128, gain));
				        const double hard_peak = peak(hard.render(44100, 128, gain));
				        expect(hard_peak / soft_peak).to_be_greater_than(2.);
			        }
		        }
	        });

	    it(
	        "works out the same mode weights when only they're redone as when everything is", _ {
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        const std::array<Argon<float>, 2> ratios = engine::modal_internal::modal_ratios(family, 0.5f);
			        for (const float position : {0.f, 0.2f, 0.5f}) {
				        const engine::ModalCoeffs all =
				            engine::modal_coeffs<true>(family, ratios, increment, 0.5f, 0.5f, position, 4.f);
				        const std::array<Argon<float>, 2> weights =
				            engine::modal_internal::modal_input_coeffs(family, ratios, increment, 0.5f, position, 4.f);
				        for (size_t h = 0; h < 2; h++) {
					        std::array<float, 4> expected{};
					        std::array<float, 4> got{};
					        Argon<float> a = all.b[h];
					        Argon<float> b = weights[h];
					        a.StoreTo(expected.data());
					        b.StoreTo(got.data());
					        for (size_t i = 0; i < 4; i++) {
						        expect(got[i]).to_equal(expected[i]);
					        }
				        }
			        }
		        }
	        });

	    it(
	        "keeps its modes stable and in range at the ends of every param", _ {
		        bool sane = true;
		        for (const double hz : {20., 440., 8000., 20000.}) {
			        for (const float damping : {0.f, 1.f, 2.f}) {
				        for (const float shape : {-1.f, 0.f, 1.f, 3.f}) {
					        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
						        Voice voice{Exciter::NOISE, family, hz, damping, shape};
						        for (double v : voice.render(4096)) {
							        sane = sane && std::isfinite(v) && std::abs(v) <= 1.;
						        }
					        }
				        }
			        }
		        }
		        expect(sane).to_be_true();
	        });
    });

CPPSPEC_SPEC(physical_modal)
