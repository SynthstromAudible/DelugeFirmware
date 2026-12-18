#include "dsp/compressor/multiband.h"
#include "dsp/filter/allpass_crossover.h"
#include "dsp/filter/lr_crossover.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// DOTT, the 3-band OTT-style compressor (dsp/compressor/multiband.h), and its crossovers: the bands summing back to
// the input, DOTT passing audio through untouched at 1:1 (stereo image included), compressing loud signals and lifting
// quiet ones, the blend knob, and long or odd-length buffers.

namespace {

using deluge::dsp::MultibandCompressor;
namespace filter = deluge::dsp::filter;

constexpr double kTau = 6.283185307179586;
constexpr double kLevel = 8388608.0; // 2^23: a normal level, ~6 dB under the soft clip knee

/// A stereo sine: left and right in phase (mid only), or in antiphase (side only).
std::vector<StereoSample> sine(double amplitude, double hz, size_t count, bool antiphase = false) {
	std::vector<StereoSample> out(count);
	for (size_t i = 0; i < count; i++) {
		auto s = static_cast<q31_t>(amplitude * std::sin(kTau * hz * static_cast<double>(i) / 44100.));
		out[i] = {.l = s, .r = antiphase ? -s : s};
	}
	return out;
}

/// RMS of the mid ((l + r) / 2) or side ((l - r) / 2) signal over [from, end)
double rms(const std::vector<StereoSample>& v, size_t from, bool side) {
	double sum = 0;
	for (size_t i = from; i < v.size(); i++) {
		double x = side ? (double(v[i].l) - double(v[i].r)) / 2 : (double(v[i].l) + double(v[i].r)) / 2;
		sum += x * x;
	}
	return std::sqrt(sum / static_cast<double>(v.size() - from));
}

/// Render in blocks of blockSize, like the audio engine does
void render(MultibandCompressor& comp, std::vector<StereoSample>& buffer, size_t blockSize) {
	for (size_t i = 0; i < buffer.size(); i += blockSize) {
		comp.render(std::span{buffer}.subspan(i, std::min(blockSize, buffer.size() - i)));
	}
}

/// A compressor at 1:1 whose bands all have unity width: Character in the Timing zone (bass width is only unity with
/// the "weird" crossovers, so this is checked well above the low crossover), and the low crossover at its lowest.
std::unique_ptr<MultibandCompressor> transparentCompressor() {
	auto comp = std::make_unique<MultibandCompressor>();
	comp->setCharacter(ONE_Q31 / 8); // start of zone 1, Timing: mid and high width 1.0
	comp->setLowCrossoverKnob(0);    // 50 Hz
	comp->setHighCrossoverKnob(0);   // 200 Hz
	comp->setAllRatios(0);
	return comp;
}

template <typename Crossover>
double worstReconstructionError(Crossover& xover) {
	xover.setLowCrossover(150.f);
	xover.setHighCrossover(2500.f);
	double worst = 0;
	for (size_t i = 0; i < 4096; i++) {
		auto l = static_cast<q31_t>(kLevel
		                            * (std::sin(kTau * 97. * i / 44100.) + 0.5 * std::sin(kTau * 5100. * i / 44100.)));
		auto r = static_cast<q31_t>(kLevel * std::sin(kTau * 1300. * i / 44100.));
		filter::CrossoverBands bl{};
		filter::CrossoverBands br{};
		xover.processStereo(l, r, bl, br);
		double sum_l = double(bl.low) + double(bl.mid) + double(bl.high);
		double sum_r = double(br.low) + double(br.mid) + double(br.high);
		worst = std::max({worst, std::abs(sum_l - l), std::abs(sum_r - r)});
	}
	return worst;
}

} // namespace

describe multiband_compressor(
    "Multiband compressor (DOTT)", $ {
	    it(
	        "splits into bands that sum back to the input, for the 6 dB allpass and Linkwitz-Riley crossovers", _ {
		        filter::AllpassCrossoverLR1 ap1;
		        filter::LR2CrossoverFast lr2;
		        filter::LR4CrossoverFast lr4;
		        expect(worstReconstructionError(ap1)).to_be_less_than(64.);
		        expect(worstReconstructionError(lr2)).to_be_less_than(4.);
		        expect(worstReconstructionError(lr4)).to_be_less_than(4.);
	        });

	    it(
	        "keeps a low tone out of the high band, and a high tone out of the low and mid bands", _ {
		        filter::LR4CrossoverFull xover;
		        xover.setLowCrossover(200.f);
		        xover.setHighCrossover(2000.f);
		        auto measure = [&](double hz) {
			        xover.reset();
			        std::array<double, 3> energy{};
			        for (size_t i = 0; i < 8192; i++) {
				        auto s = static_cast<q31_t>(kLevel * std::sin(kTau * hz * i / 44100.));
				        filter::CrossoverBands b{};
				        filter::CrossoverBands unused{};
				        xover.processStereo(s, s, b, unused);
				        if (i >= 4096) {
					        energy[0] += double(b.low) * b.low;
					        energy[1] += double(b.mid) * b.mid;
					        energy[2] += double(b.high) * b.high;
				        }
			        }
			        return energy;
		        };
		        auto low = measure(50.);
		        auto high = measure(10000.);
		        // The bands come from one-pole lowpasses and subtraction, so a tone below the low crossover also leaks
		        // into the mid band (about as much as is in the low band), but hardly into the high band.
		        expect(low[0]).to_be_greater_than(50. * low[2]); // ~20 dB down two octaves under the low crossover
		        expect(high[2]).to_be_greater_than(100. * (high[0] + high[1]));
	        });

	    it(
	        "maps the crossover knobs to 50 Hz-2 kHz and 200 Hz-8 kHz, keeping the high one 100 Hz above the low", _ {
		        MultibandCompressor comp;
		        comp.setLowCrossoverKnob(0);
		        comp.setHighCrossoverKnob(0);
		        expect(comp.getLowCrossoverHz()).to_be_between(49.9f, 50.1f);
		        expect(comp.getHighCrossoverHz()).to_be_between(199.9f, 200.1f);
		        comp.setLowCrossoverKnob(ONE_Q31);
		        expect(comp.getLowCrossoverHz()).to_be_between(1990.f, 2010.f);
		        expect(comp.getHighCrossoverHz()).to_be_between(2090.f, 2110.f);
		        comp.setHighCrossoverKnob(ONE_Q31);
		        expect(comp.getHighCrossoverHz()).to_be_between(7950.f, 8050.f);
	        });

	    it(
	        "passes a mono signal through untouched at 1:1", _ {
		        auto comp = transparentCompressor();
		        auto in = sine(kLevel, 1000., 8192);
		        auto out = in;
		        render(*comp, out, 128);
		        double worst = 0;
		        for (size_t i = 0; i < in.size(); i++) {
			        worst =
			            std::max({worst, std::abs(double(out[i].l) - in[i].l), std::abs(double(out[i].r) - in[i].r)});
		        }
		        expect(worst).to_be_less_than(kLevel * 0.001);
	        });

	    it(
	        "keeps the stereo image at unity width (the side signal used to come out halved)", _ {
		        for (size_t block_size : {128uz, 7uz}) { // 7 also runs the scalar tail after each 4-sample vector
			        auto comp = transparentCompressor();
			        auto in = sine(kLevel, 6000., 8192, true);
			        auto out = in;
			        render(*comp, out, block_size);
			        double ratio = rms(out, 1024, true) / rms(in, 1024, true);
			        expect(ratio).to_be_between(0.97, 1.03);
		        }
	        });

	    it(
	        "turns a loud signal down when the ratio and the threshold knob are up", _ {
		        auto comp = transparentCompressor();
		        comp->setAllRatios(ONE_Q31);
		        comp->setAllThresholds(0); // what the threshold param at its maximum gives
		        auto in = sine(kLevel, 1000., 22050);
		        auto out = in;
		        render(*comp, out, 128);
		        expect(rms(out, 11025, false)).to_be_less_than(rms(in, 11025, false) * 0.5);
		        expect(comp->getBandGainReduction(1)).to_be_less_than(0);
	        });

	    it(
	        "brings a quiet signal up when the ratio is up", _ {
		        auto comp = transparentCompressor();
		        comp->setAllRatios(ONE_Q31);
		        auto in = sine(32768., 1000., 22050);
		        auto out = in;
		        render(*comp, out, 128);
		        expect(rms(out, 11025, false)).to_be_greater_than(rms(in, 11025, false) * 2.);
		        expect(comp->getBandGainReduction(1)).to_be_greater_than(0);
	        });

	    it(
	        "passes the dry signal at blend 0", _ {
		        auto comp = transparentCompressor();
		        comp->setAllRatios(ONE_Q31);
		        comp->setBlend(0);
		        auto in = sine(kLevel, 1000., 4096);
		        auto out = in;
		        render(*comp, out, 128);
		        double worst = 0;
		        for (size_t i = 0; i < in.size(); i++) {
			        worst = std::max(worst, std::abs(double(out[i].l) - in[i].l));
		        }
		        expect(worst).to_be_less_than(2.);
	        });

	    it(
	        "splits a buffer longer than a block, and renders it like the same audio given block by block", _ {
		        auto whole = std::make_unique<MultibandCompressor>();
		        auto blocks = std::make_unique<MultibandCompressor>();
		        whole->setAllRatios(ONE_Q31 / 2);
		        blocks->setAllRatios(ONE_Q31 / 2);
		        auto a = sine(kLevel, 440., 1000);
		        auto b = a;
		        whole->render(a);
		        render(*blocks, b, MultibandCompressor::kMaxBlockSize);
		        bool same = std::equal(a.begin(), a.end(), b.begin(), [](const StereoSample& x, const StereoSample& y) {
			        return x.l == y.l && x.r == y.r;
		        });
		        expect(same).to_be_true();
	        });

	    it(
	        "stays under full scale and gives finite widths for every crossover type, character and vibe", _ {
		        auto comp = std::make_unique<MultibandCompressor>();
		        comp->setAllRatios(ONE_Q31);
		        comp->setOutputGain(ONE_Q31);
		        comp->setVibePhaseOffset(1.7f);
		        comp->setFeelPhaseOffset(0.4f);
		        int32_t worst_peak = 0;
		        for (uint8_t type = 0; type < MultibandCompressor::kNumCrossoverTypes; type++) {
			        comp->setCrossoverType(type);
			        for (int32_t step = 0; step <= 16; step++) {
				        q31_t knob = step == 16 ? ONE_Q31 : step * (ONE_Q31 / 16);
				        comp->setCharacter(knob);
				        comp->setVibe(ONE_Q31 - knob);
				        for (int k = 0; k < 3; k++) {
					        expect(std::isfinite(comp->getWidth(k))).to_be_true();
				        }
				        auto buffer = sine(2. * kLevel, 300. + (400. * step), 256, step % 2 == 1);
				        comp->render(buffer);
				        for (const auto& s : buffer) {
					        worst_peak = std::max({worst_peak, std::abs(s.l), std::abs(s.r)});
				        }
			        }
		        }
		        expect(comp->getCrossoverType()).to_equal(MultibandCompressor::kNumCrossoverTypes - 1);
		        // even at +16 dB output gain the soft clip (which halves what's over its knee) keeps it off full scale
		        expect(worst_peak).to_be_less_than(ONE_Q31 / 8 * 7);
	        });

	    it(
	        "names character and vibe zones from the knob, 8 zones each", _ {
		        using deluge::dsp::computeZoneQ31;
		        expect(computeZoneQ31(0, 8).index).to_equal(0);
		        expect(computeZoneQ31(0, 8).position).to_equal(0.f);
		        expect(computeZoneQ31((ONE_Q31 / 8 * 3) + (ONE_Q31 / 16), 8).index).to_equal(3);
		        expect(computeZoneQ31((ONE_Q31 / 8 * 3) + (ONE_Q31 / 16), 8).position).to_be_between(0.49f, 0.51f);
		        expect(computeZoneQ31(ONE_Q31, 8).index).to_equal(7);
		        expect(computeZoneQ31(ONE_Q31, 8).position).to_be_less_than(1.f);
		        MultibandCompressor comp;
		        comp.setCharacter(ONE_Q31);
		        expect(static_cast<int>(comp.getCharacterZone())).to_equal(7);
		        comp.setVibe((ONE_Q31 / 8 * 2) + 1);
		        expect(static_cast<int>(comp.getVibeZone())).to_equal(2);
	        });
    });

CPPSPEC_SPEC(multiband_compressor)
