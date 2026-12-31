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
		        // The tierce, a minor third (1.183) at structure 0, a major third (1.232) at 1
		        Voice bell{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> b = bell.render(16384);
		        expect(level_at(b, 220. * 1.183) / level_at(b, 220. * 1.2322)).to_be_greater_than(10.);
		        Voice major{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> m = major.render(16384);
		        expect(level_at(m, 220. * 1.2322) / level_at(m, 220. * 1.183)).to_be_greater_than(10.);
	        });

	    it(
	        "tunes a drum from a membrane's modes to a timpani's", _ {
		        // Driven by noise that's gone on a while, which leaves it at its pitch: a new note stretches it sharp
		        // (kPitchDrop)
		        Voice membrane{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, 0.f, 0.f};
		        // The membrane's (2,1) mode at 1.3403 the note, where the timpani's is at 1.51, the 3 : 2 above it. The
		        // membrane's is struck lightly (weight 0.1), so it stands only about 4.7 times over where the other is
		        const std::vector<double> d = membrane.bowed_at(0x1p30f).render(16384);
		        expect(level_at(d, 220. * 1.3403) / level_at(d, 220. * 1.510)).to_be_greater_than(3.);
		        Voice timpani{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, 1.f, 0.f};
		        const std::vector<double> t = timpani.bowed_at(0x1p30f).render(16384);
		        expect(level_at(t, 220. * 1.510) / level_at(t, 220. * 1.3403)).to_be_greater_than(5.);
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
				        for (const float hardness : {-1.f, 1.f}) {
					        // Noise's timbre above 0 holds it: its plain noise is at 0. At −1 its bursts are too few
					        // for a render this short, which can have none: thinned at −0.5
					        const float timbre = exciter == Exciter::NOISE ? std::min(0.5f * hardness, 0.f) : hardness;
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
	        "lets a church bell's upper modes die away soon, and a major bell's ring on", _ {
		        // Each end's slope: how much faster a mode decays per unit of its ratio above the fundamental, from two
		        // modes' decays (−log r, minus_a2 = −r²). The church bell's fundamental is its second mode, under its
		        // hum
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        const auto slope = [&](float structure, size_t fundamental, size_t upper, double ratio) {
			        const engine::ModalCoeffs coeffs =
			            engine::modal_coeffs(Resonator::BELL, increment, 0.5f, structure, 0.f, false);
			        const std::array<float, 8> minus_r2 = unpack(coeffs.minus_a2);
			        const double base = -std::log(-static_cast<double>(minus_r2[fundamental]));
			        const double top = -std::log(-static_cast<double>(minus_r2[upper]));
			        return ((top / base) - 1.) / (ratio - 1.);
		        };
		        expect(slope(0.f, 1, 6, 3.2)).to_be_greater_than(1.);
		        // The upper mode's ratio at 1 is the warped one, not 8.2
		        const std::array<Argon<float>, 2> top = engine::modal_internal::modal_ratios(
		            Resonator::BELL, engine::modal_internal::family_bends(Resonator::BELL, 1.f));
		        Argon<float> top_high = top[1];
		        expect(slope(1.f, 1, 7, static_cast<double>(top_high.GetLane<3>()))).to_be_between(0.25, 0.35);
	        });

	    it(
	        "bends every mode at once, evenly in pitch, to its family's other end", _ {
		        const auto ratios_at = [](Resonator family, float structure) {
			        return unpack(engine::modal_internal::modal_ratios(
			            family, engine::modal_internal::family_bends(family, structure)));
		        };
		        bool even = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        const std::array<float, 8> from = ratios_at(family, 0.f);
			        const std::array<float, 8> half = ratios_at(family, 0.5f);
			        const std::array<float, 8> to = ratios_at(family, 1.f);
			        for (size_t m = 0; m < 8; m++) {
				        // Structure 0 is the family's table, as it is
				        even = even && from[m] == engine::modal_internal::family_of(family).ratios[m];
				        // Halfway in structure is halfway in pitch, within a cent. The drum's within 13: its stretch is
				        // linear in ratio above the note, not in pitch, and its top mode, bent furthest, is 12.5 cents
				        // sharp of halfway
				        const double within = family == Resonator::DRUM ? 13. : 1.;
				        const double middle = std::sqrt(static_cast<double>(from[m]) * static_cast<double>(to[m]));
				        even = even && std::abs(1200. * std::log2(static_cast<double>(half[m]) / middle)) < within;
			        }
		        }
		        expect(even).to_be_true();
		        // The ends it's bent to: a marimba's 1 : 4 : 10, and a timpani's (2,1) mode at 1.5 its (1,1), the note
		        const std::array<float, 8> marimba = ratios_at(Resonator::BAR, 1.f);
		        expect(static_cast<double>(marimba[1])).to_be_between(3.99, 4.01);
		        expect(static_cast<double>(marimba[2])).to_be_between(9.9, 10.1);
		        const std::array<float, 8> timpani = ratios_at(Resonator::DRUM, 1.f);
		        expect(static_cast<double>(timpani[1])).to_equal(1.);
		        expect(static_cast<double>(timpani[3])).to_be_between(1.509, 1.511);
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
					        const engine::ModalCoeffs coeffs = engine::modal_coeffs(
					            family, increment, damping, static_cast<float>(step) / 20.f, 0.f, false);
					        const std::array<float, 8> minus_r2 = unpack(coeffs.minus_a2);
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
		        // After the strike or pluck is over, while it's more than a cent sharp: never higher than the block
		        // before, and lower than it was 256 samples ago, as often as it's moved on (part.cpp's kSettleEvery)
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
			        for (size_t b = 2; b < stretches.size(); b++) {
				        if (stretches[b - 1] >= 0.000578f) {
					        falling = falling && stretches[b] <= stretches[b - 1] && stretches[b] < stretches[b - 2];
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
		        expect(sharpest(1.f, kTypicalGain * 64.f, 130.81))
		            .to_be_less_than(2.0001 * static_cast<double>(engine::modal_internal::kPitchDrop[2]));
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
			        const engine::ModeBends bends = engine::modal_internal::family_bends(family, 0.5f);
			        const std::array<Argon<float>, 2> ratios = engine::modal_internal::modal_ratios(family, bends);
			        const std::array<Argon<float>, 2> factors =
			            engine::modal_internal::modal_decays(family, bends, ratios);
			        for (const float position : {0.f, 0.2f, 0.5f}) {
				        const engine::ModalCoeffs all =
				            engine::modal_coeffs(family, ratios, factors, increment, 0.5f, 0.5f, position, true);
				        const std::array<Argon<float>, 2> weights =
				            engine::modal_internal::modal_input_coeffs(family, ratios, increment, 0.5f, position);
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

	    it(
	        "keeps the bell's hum, prime and nominal where they are, and takes its tierce to a major third", _ {
		        const auto cents = [](float got, double want) {
			        return std::abs(1200. * std::log2(static_cast<double>(got) / want));
		        };
		        // What's off, named by its mode and structure, so a failure says which
		        std::string off;
		        const auto check = [&](size_t mode, float structure, double got, double want, double limit) {
			        const double c = cents(static_cast<float>(got), want);
			        if (c >= limit) {
				        off += "mode " + std::to_string(mode) + " at structure " + std::to_string(structure) + ": "
				               + std::to_string(c) + " cents; ";
			        }
		        };
		        for (const float structure : {0.f, 0.5f, 1.f}) {
			        const std::array<float, 8> m = unpack(engine::modal_internal::modal_ratios(
			            Resonator::BELL, engine::modal_internal::family_bends(Resonator::BELL, structure)));
			        check(0, structure, m[0], 0.5, 0.1);
			        check(1, structure, m[1], 1., 0.1);
			        check(4, structure, m[4], 2., 0.1);
			        if (structure == 1.f) {
				        check(3, structure, m[3], 1.232, 5.);
				        check(2, structure, m[2], 1.004, 3.);
			        }
		        }
		        expect(off).to_equal(std::string{});
	        });

	    it(
	        "tunes a bar from a free bar's modes, raised to a power, to a marimba's", _ {
		        // The free-free bar's mode ratios raised to 1 + s·(q − 1), q the power that tunes its second mode to 4
		        const double q = 2. / std::log2(2.756);
		        const double bar[8] = {1, 2.756, 5.404, 8.933, 13.344, 18.638, 24.814, 31.870};
		        double worst_bar = 0.;
		        for (const float s : {0.f, 0.25f, 0.5f, 0.75f, 1.f}) {
			        const std::array<float, 8> m = unpack(engine::modal_internal::modal_ratios(
			            Resonator::BAR, engine::modal_internal::family_bends(Resonator::BAR, s)));
			        for (size_t i = 0; i < 8; i++) {
				        const double want = std::pow(bar[i], 1. + (s * (q - 1.)));
				        const double off = std::abs(1200. * std::log2(static_cast<double>(m[i]) / want));
				        worst_bar = std::max(worst_bar, off);
			        }
		        }
		        expect(worst_bar).to_be_less_than(2.);
	        });

	    it(
	        "tunes the drum to its (1,1) mode, the thud below", _ {
		        const auto ratios_at = [](float structure) {
			        return unpack(engine::modal_internal::modal_ratios(
			            Resonator::DRUM, engine::modal_internal::family_bends(Resonator::DRUM, structure)));
		        };
		        for (const float s : {0.f, 0.5f, 1.f}) {
			        expect(ratios_at(s)[1]).to_equal(1.f);
		        }
		        // The membrane's (0,1), (1,1) and its pair 8 cents sharp, (2,1), (0,2), (3,1), (1,2), (4,1) over (1,1);
		        // and stretched by 1.5, the timpani's 1 : 1.5 : 2 : 2.5 above the note and the thud an octave under it
		        const double membrane[8] = {0.6276, 1, 1.00463, 1.3403, 1.4406, 1.6651, 1.8309, 1.9804};
		        const double timpani[8] = {0.497, 1, 1.00695, 1.510, 1.661, 1.998, 2.246, 2.471};
		        const std::array<float, 8> from = ratios_at(0.f);
		        const std::array<float, 8> to = ratios_at(1.f);
		        const auto cents_off = [](float got, double want) {
			        return std::abs(1200. * std::log2(static_cast<double>(got) / want));
		        };
		        for (size_t i = 0; i < 8; i++) {
			        expect(cents_off(from[i], membrane[i])).to_be_less_than(0.5);
			        expect(cents_off(to[i], timpani[i])).to_be_less_than(1.);
		        }
	        });

	    it(
	        "leaves a family's base modes exactly as they are with no bends", _ {
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        const std::array<float, 8> m =
			            unpack(engine::modal_internal::modal_ratios(family, engine::ModeBends{}));
			        bool same = true;
			        for (size_t i = 0; i < 8; i++) {
				        same = same && m[i] == engine::modal_internal::family_of(family).ratios[i];
			        }
			        expect(same).to_be_true();
		        }
	        });

	    it(
	        "bends the same whatever the structure's taken past its ends", _ {
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        expect(engine::modal_internal::family_bends(family, -0.5f)
			               == engine::modal_internal::family_bends(family, 0.f))
			            .to_be_true();
			        expect(engine::modal_internal::family_bends(family, 1.5f)
			               == engine::modal_internal::family_bends(family, 1.f))
			            .to_be_true();
		        }
	        });

	    it(
	        "lets the drum's thud die fast and its (1,1) ring last", _ {
		        // A mode's decay per sample is −log r, and minus_a2 = −r² (so −ln(−minus_a2) is twice it, the same in
		        // proportion). Each ring mode decays 1 + slope·(ratio − 1) times as fast as the note, and the (0,1)
		        // thud, under the note, ratio^slope times plus the radiation it takes; the decay bend scales them all
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        namespace mi = engine::modal_internal;
		        for (const float structure : {0.f, 1.f}) {
			        const engine::ModalCoeffs coeffs =
			            engine::modal_coeffs(Resonator::DRUM, increment, 0.5f, structure, 0.f, false);
			        const std::array<float, 8> minus_a2 = unpack(coeffs.minus_a2);
			        std::array<double, 8> decay{};
			        for (size_t m = 0; m < 8; m++) {
				        decay[m] = -std::log(-static_cast<double>(minus_a2[m]));
			        }
			        expect(*std::min_element(decay.begin(), decay.end())).to_equal(decay[1]);
			        const engine::ModeBends bends = mi::family_bends(Resonator::DRUM, structure);
			        const std::array<float, 8> ratio = unpack(mi::modal_ratios(Resonator::DRUM, bends));
			        const auto slope = static_cast<double>(bends.slope);
			        const double thud = std::pow(static_cast<double>(ratio[0]), slope) + bends.radiation;
			        expect(thud).to_be_greater_than(2.);
			        expect(decay[0] / decay[1]).to_be_between(thud * 0.98, thud * 1.02);
			        for (const size_t m : {size_t{3}, size_t{5}, size_t{6}, size_t{7}}) {
				        const double want = 1. + (slope * (static_cast<double>(ratio[m]) - 1.));
				        expect(decay[m] / decay[1]).to_be_between(want * 0.98, want * 1.02);
			        }
		        }
	        });

	    it(
	        "keeps any combination of bends in order, with the fundamental at 1", _ {
		        namespace mi = engine::modal_internal;
		        bool sane = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        // The bell's note is its prime, over its hum; the drum's its (1,1) mode, over the thud
			        const size_t fundamental = family == Resonator::BAR ? 0 : 1;
			        for (int32_t combo = 0; combo < 486; combo++) {
				        const engine::ModeBends bends = bends_of_combo(combo);
				        const std::array<Argon<float>, 2> r = mi::modal_ratios(family, bends);
				        const std::array<float, 8> m = unpack(r);
				        sane = sane && std::abs(m[fundamental] - 1.f) < 1e-5f;
				        for (size_t i = 0; i < 8; i++) {
					        sane = sane && std::isfinite(m[i]) && m[i] > 0.f && (i == 0 || m[i] >= m[i - 1]);
				        }
			        }
		        }
		        expect(sane).to_be_true();
	        });

	    it(
	        "lets every mode die away under any combination of bends", _ {
		        namespace mi = engine::modal_internal;
		        constexpr auto increment = static_cast<uint32_t>(110. / 44100. * 4294967296.);
		        bool decays = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (int32_t combo = 0; combo < 486; combo++) {
				        const engine::ModeBends bends = bends_of_combo(combo);
				        const std::array<Argon<float>, 2> r = mi::modal_ratios(family, bends);
				        for (const float slope : {0.f, 10.f}) {
					        for (const float damping : {1e-12f, 1.f}) {
						        engine::ModeBends sloped = bends;
						        sloped.slope = slope;
						        const engine::ModalCoeffs coeffs =
						            engine::modal_coeffs(family, r, mi::modal_decays(family, sloped, r), increment,
						                                 damping, 0.5f, 0.f, false);
						        const std::array<float, 8> minus_a2 = unpack(coeffs.minus_a2);
						        for (const float m : minus_a2) {
							        decays = decays && m > -1.f && m <= 0.f;
						        }
					        }
				        }
			        }
		        }
		        expect(decays).to_be_true();
	        });

	    it(
	        "radiates only the drum's m = 0 modes, by the radiation bend", _ {
		        namespace mi = engine::modal_internal;
		        const std::array<Argon<float>, 2> r = mi::modal_ratios(Resonator::DRUM, {});
		        const std::array<float, 8> plain = unpack(mi::modal_decays(Resonator::DRUM, {.slope = 2.f}, r));
		        const std::array<float, 8> radiated =
		            unpack(mi::modal_decays(Resonator::DRUM, {.slope = 2.f, .radiation = 5.f}, r));
		        for (size_t i = 0; i < 8; i++) {
			        const double ring = (i == 0 || i == 4) ? 5. : 0.;
			        expect(static_cast<double>(radiated[i] - plain[i])).to_be_between(ring - 1e-5, ring + 1e-5);
		        }
	        });

	    it(
	        "leaves bar and bell decays alone whatever the radiation", _ {
		        namespace mi = engine::modal_internal;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL}) {
			        const std::array<Argon<float>, 2> r = mi::modal_ratios(family, {});
			        const std::array<float, 8> none = unpack(mi::modal_decays(family, {.slope = 1.f}, r));
			        const std::array<float, 8> full =
			            unpack(mi::modal_decays(family, {.slope = 1.f, .radiation = 20.f}, r));
			        for (size_t i = 0; i < 8; i++) {
				        expect(full[i]).to_equal(none[i]);
			        }
		        }
	        });

	    it(
	        "takes the drum's radiation and decay from its recipe at either end", _ {
		        namespace mi = engine::modal_internal;
		        expect(mi::family_bends(Resonator::DRUM, 0.f).radiation).to_equal(mi::kDrumRadiation);
		        expect(mi::family_bends(Resonator::DRUM, 1.f).radiation).to_equal(mi::kDrumRadiation);
		        expect(mi::family_bends(Resonator::DRUM, 0.f).decay).to_equal(mi::kDrumDecay);
		        expect(mi::family_bends(Resonator::DRUM, 1.f).decay).to_equal(mi::kDrumDecay);
		        // Bar and bell ring as long as they did
		        expect(mi::family_bends(Resonator::BAR, 0.5f).decay).to_equal(1.f);
		        expect(mi::family_bends(Resonator::BELL, 0.5f).decay).to_equal(1.f);
	        });

	    it(
	        "decays every mode faster by the decay bend", _ {
		        namespace mi = engine::modal_internal;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        const std::array<Argon<float>, 2> r = mi::modal_ratios(family, {});
			        const std::array<float, 8> once =
			            unpack(mi::modal_decays(family, {.slope = 2.f, .radiation = 5.f}, r));
			        const std::array<float, 8> twice =
			            unpack(mi::modal_decays(family, {.slope = 2.f, .radiation = 5.f, .decay = 2.f}, r));
			        for (size_t i = 0; i < 8; i++) {
				        expect(static_cast<double>(twice[i]))
				            .to_be_between(2. * once[i] * (1. - 1e-6), 2. * once[i] * (1. + 1e-6));
			        }
		        }
	        });

	    it(
	        "keeps the thud above kMinRatio and decaying on low notes", _ {
		        // The timpani's thud is an octave under the note: on a 30 Hz note, at 15 Hz
		        namespace mi = engine::modal_internal;
		        const engine::ModalCoeffs coeffs =
		            engine::modal_coeffs(Resonator::DRUM, increment_of(30.), 0.5f, 1.f, 0.f, false);
		        const std::array<float, 8> ratio =
		            unpack(mi::modal_ratios(Resonator::DRUM, mi::family_bends(Resonator::DRUM, 1.f)));
		        expect(ratio[0]).to_be_greater_than(mi::kMinRatio);
		        const std::array<float, 8> minus_a2 = unpack(coeffs.minus_a2);
		        expect(minus_a2[0]).to_be_greater_than(-1.f);
		        expect(minus_a2[0]).to_be_less_than(0.f);
	        });

	    it(
	        "silences modes bent past Nyquist on high notes", _ {
		        namespace mi = engine::modal_internal;
		        constexpr auto increment = static_cast<uint32_t>(4000. / 44100. * 4294967296.);
		        const engine::ModeBends bends{.power = 2.f, .stiffness = 4.f};
		        const std::array<Argon<float>, 2> r = mi::modal_ratios(Resonator::BAR, bends);
		        const engine::ModalCoeffs coeffs = engine::modal_coeffs(
		            Resonator::BAR, r, mi::modal_decays(Resonator::BAR, bends, r), increment, 0.5f, 0.5f, 0.f, false);
		        const std::array<float, 8> ratio = unpack(r);
		        const std::array<float, 8> a1 = unpack(coeffs.a1);
		        const std::array<float, 8> minus_a2 = unpack(coeffs.minus_a2);
		        bool silent = true;
		        bool any_silenced = false;
		        bool any_sounding = false;
		        for (size_t i = 0; i < 8; i++) {
			        silent = silent && std::isfinite(a1[i]) && std::isfinite(minus_a2[i]);
			        if (static_cast<double>(ratio[i]) * 4000. > 0.45 * 44100.) {
				        any_silenced = true;
				        silent = silent && a1[i] == 0.f && minus_a2[i] == 0.f;
			        }
			        else if (a1[i] != 0.f && minus_a2[i] != 0.f) {
				        any_sounding = true;
			        }
		        }
		        expect(silent).to_be_true();
		        expect(any_silenced).to_be_true();
		        // Not everything's silenced, only what's bent past the cutoff
		        expect(any_sounding).to_be_true();
	        });

	    it(
	        "keeps the decay slope's factor joined and positive below the note", _ {
		        namespace mi = engine::modal_internal;
		        for (const float slope : {0.3f, 1.2f, 8.f, 10.f}) {
			        const auto factor = [&](float r) {
				        Argon<float> f = mi::slope_factor(Argon<float>{r}, slope);
				        const float lane = f.GetLane<0>();
				        return lane;
			        };
			        expect(static_cast<double>(factor(1.f))).to_be_between(1. - 1e-6, 1. + 1e-6);
			        const double limit = 0.01 * static_cast<double>(slope);
			        expect(static_cast<double>(factor(0.999f))).to_be_between(1. - limit, 1. + limit);
			        expect(static_cast<double>(factor(1.001f))).to_be_between(1. - limit, 1. + limit);
			        bool sane = true;
			        for (int32_t i = 0; i < 200; i++) {
				        const float r = std::pow(0.01f, static_cast<float>(i) / 200.f);
				        const float f = factor(r);
				        sane = sane && std::isfinite(f) && f > 0.f && f <= 1.f;
			        }
			        expect(sane).to_be_true();
		        }
	        });

	    it(
	        "decays bar and bell modes at and above the note along the slope's straight line", _ {
		        namespace mi = engine::modal_internal;
		        bool same = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL}) {
			        for (const float structure : {0.f, 1.f}) {
				        const engine::ModeBends bends = mi::family_bends(family, structure);
				        const auto ratios = mi::modal_ratios(family, bends);
				        const std::array<float, 8> r = unpack(ratios);
				        const std::array<float, 8> f = unpack(mi::modal_decays(family, bends, ratios));
				        for (size_t i = 0; i < 8; i++) {
					        if (r[i] >= 1.f) {
						        const double want =
						            1. + static_cast<double>(bends.slope) * (static_cast<double>(r[i]) - 1.);
						        same = same && std::abs(static_cast<double>(f[i]) - want) <= 1e-5 * want;
					        }
				        }
			        }
		        }
		        expect(same).to_be_true();
		        // The bell's hum, an octave under the note, decays as ratio^slope: 0.5^1.2
		        const engine::ModeBends bell = mi::family_bends(Resonator::BELL, 0.f);
		        const std::array<float, 8> hum =
		            unpack(mi::modal_decays(Resonator::BELL, bell, mi::modal_ratios(Resonator::BELL, bell)));
		        expect(static_cast<double>(hum[0])).to_be_between(0.435275 - 1e-4, 0.435275 + 1e-4);
	        });

	    it(
	        "plays the same modes to the bit through the loops for fewer of them or with nothing coming in", _ {
		        engine::CoefficientCache::Modal modes{};
		        for (size_t m = 0; m < 8; m++) {
			        const float radius = 0.999f - (0.0005f * static_cast<float>(m));
			        modes.a1[m] = 2.f * radius * std::cos(0.05f + (0.3f * static_cast<float>(m)));
			        modes.minus_a2[m] = -radius * radius;
			        modes.b[m] = 0.1f;
		        }
		        const auto play = [&](auto loop, engine::ModalState state, bool struck) {
			        std::vector<float> out;
			        for (const int32_t n : {128, 37, 3, 64}) {
				        alignas(16) std::array<float, engine::kMaxBlock> block{};
				        if (struck && out.empty()) {
					        block[1] = 1.f;
				        }
				        loop(n, block.data(), block.data(), 0.5f, modes, state);
				        out.insert(out.end(), block.begin(), block.begin() + n);
			        }
			        out.insert(out.end(), std::begin(state.modes), std::end(state.modes));
			        out.insert(out.end(), std::begin(state.previous), std::end(state.previous));
			        return out;
		        };
		        engine::ModalState ringing{};
		        for (size_t m = 0; m < 8; m++) {
			        ringing.modes[m] = 0.1f * static_cast<float>(m + 1);
			        ringing.previous[m] = -0.05f * static_cast<float>(m);
		        }
		        const std::vector<float> all = play(engine::render_modal<true, true>, ringing, false);
		        expect(all == play(engine::render_modal<false, true>, ringing, false)).to_be_true();
		        // With the upper four at rest
		        engine::stop_upper(ringing);
		        expect(engine::upper_at_rest(ringing)).to_be_true();
		        const std::vector<float> lower = play(engine::render_modal<true, true>, ringing, false);
		        expect(lower == all).to_be_false();
		        expect(lower == play(engine::render_modal<false, false>, ringing, false)).to_be_true();
		        // And silenced, with something coming in
		        for (size_t m = 4; m < 8; m++) {
			        modes.a1[m] = modes.minus_a2[m] = modes.b[m] = 0.f;
		        }
		        expect(engine::upper_unheard(modes)).to_be_true();
		        const std::vector<float> struck = play(engine::render_modal<true, true>, ringing, true);
		        expect(struck == lower).to_be_false();
		        expect(struck == play(engine::render_modal<true, false>, ringing, true)).to_be_true();
	        });

	    it(
	        "computes a free bar's and a membrane's modes from their physics", _ {
		        const auto& bar = engine::modal_internal::kFreeBar;
		        const auto& drum = engine::modal_internal::kMembrane;
		        expect(std::abs(bar[1] - 2.75654f)).to_be_less_than(1e-4);
		        // The membrane's over its (1,1) mode, the drum's note: (0,1) is j(0,1)/j(1,1) under it
		        expect(drum[1]).to_equal(1.f);
		        expect(std::abs(drum[0] - 0.627612f)).to_be_less_than(1e-4);
		        const double bar_ref[8] = {1, 2.756, 5.404, 8.933, 13.344, 18.638, 24.814, 31.870};
		        const double drum_ref[8] = {0.6276, 1, 1.00463, 1.3403, 1.4406, 1.6651, 1.8309, 1.9804};
		        for (size_t m = 0; m < 8; m++) {
			        expect(std::abs(1200. * std::log2(bar[m] / bar_ref[m]))).to_be_less_than(0.5);
			        expect(std::abs(1200. * std::log2(drum[m] / drum_ref[m]))).to_be_less_than(1.);
			        if (m > 0) {
				        expect(bar[m]).to_be_greater_than(bar[m - 1]);
				        expect(drum[m]).to_be_greater_than(drum[m - 1]);
			        }
		        }
	        });
    });

CPPSPEC_SPEC(physical_modal)
