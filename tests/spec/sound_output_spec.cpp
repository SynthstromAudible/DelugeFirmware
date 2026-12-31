/*
 * Copyright © 2026 Mark Adams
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
#include "cppspec.hpp"
#include "dsp/sound_output.h"
#include "dsp/voice_output.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

// The one pass that takes a sound to its output (dsp/sound_output.h) against the passes it stands in for, written out a
// sample at a time, and the one that adds a voice to its sound (dsp/voice_output.h).

namespace {

using deluge::dsp::mixSound;
using deluge::dsp::OutputLevels;

constexpr size_t kMaxFrames = 128;
// What a sample may be out by: the volume's 27 fractional bits leave the last 4 of it at 0, and it's rounded down. The
// samples here are up to 2^25, so it's 120 dB down from them
constexpr int64_t kMargin = 32;

struct Mixed {
	std::vector<StereoSample> out;
	std::vector<int32_t> reverb;
};

/// The furthest any sample of one is from the other's
int64_t furthestApart(const Mixed& a, const Mixed& b) {
	int64_t furthest = 0;
	auto look = [&](int32_t x, int32_t y) { furthest = std::max(furthest, std::abs(int64_t{x} - y)); };
	for (size_t i = 0; i < a.out.size(); i++) {
		look(a.out[i].l, b.out[i].l);
		look(a.out[i].r, b.out[i].r);
	}
	for (size_t i = 0; i < a.reverb.size(); i++) {
		look(a.reverb[i], b.reverb[i]);
	}
	return furthest;
}

/// Pan, then reverb send and volume, then the add, each on its own and with nothing rounded until the end
Mixed separately(const std::vector<q31_t>& in, bool stereoIn, bool add, const OutputLevels& levels, Mixed mixed) {
	constexpr double kUnpanned = 1 << 30;
	for (size_t i = 0; i < mixed.out.size(); i++) {
		double l = stereoIn ? in[2 * i] : in[i];
		double r = stereoIn ? in[2 * i + 1] : in[i];
		if (levels.pan) {
			l *= levels.panL / kUnpanned;
			r *= levels.panR / kUnpanned;
		}
		if (levels.reverbSend != 0) {
			mixed.reverb[i] += static_cast<int32_t>(std::llround((l + r) * levels.reverbSend / 2147483648.0));
		}
		const double volume =
		    (levels.volume + static_cast<double>(levels.volumeIncrement) * static_cast<double>(i + 1)) / (1 << 27);
		const StereoSample out{static_cast<q31_t>(std::llround(l * volume)),
		                       static_cast<q31_t>(std::llround(r * volume))};
		mixed.out[i] = add ? StereoSample{.l = mixed.out[i].l + out.l, .r = mixed.out[i].r + out.r} : out;
	}
	return mixed;
}

/// The distortion of a sine with a whole number of cycles in it, noise included, in dB relative to the sine
double distortion(const std::vector<q31_t>& samples, int32_t cycles) {
	const double step = 2 * std::numbers::pi * cycles / static_cast<double>(samples.size());
	double inPhase = 0;
	double quadrature = 0;
	for (size_t i = 0; i < samples.size(); i++) {
		inPhase += samples[i] * std::sin(step * static_cast<double>(i));
		quadrature += samples[i] * std::cos(step * static_cast<double>(i));
	}
	inPhase *= 2 / static_cast<double>(samples.size());
	quadrature *= 2 / static_cast<double>(samples.size());
	double rest = 0;
	for (size_t i = 0; i < samples.size(); i++) {
		const double angle = step * static_cast<double>(i);
		const double off = samples[i] - inPhase * std::sin(angle) - quadrature * std::cos(angle);
		rest += off * off;
	}
	const double fundamental = (inPhase * inPhase + quadrature * quadrature) / 2;
	return 10 * std::log10(rest / static_cast<double>(samples.size()) / fundamental);
}

describe sound_output(
    "Sound output", $ {
	    it(
	        "gives what pan, reverb send, volume and the add give one after the other, to within a few roundings", _ {
		        std::mt19937 random(1);
		        auto sample = [&] { return static_cast<q31_t>(random()) >> 6; };
		        int64_t furthest = 0;
		        for (int32_t options = 0; options < 16; options++) {
			        const bool stereoIn = (options & 1) != 0;
			        const bool add = (options & 2) != 0;
			        for (size_t frames = 1; frames <= kMaxFrames; frames++) {
				        const OutputLevels levels{
				            .volume = static_cast<q31_t>(random() >> 3),
				            .volumeIncrement = static_cast<q31_t>(random() >> 12) - (1 << 19),
				            .reverbSend = (options & 4) != 0 ? static_cast<q31_t>(random() >> 2) : 0,
				            .pan = (options & 8) != 0,
				            .panL = static_cast<int32_t>(random() >> 2),
				            .panR = 1073741823,
				        };
				        std::vector<q31_t> in(frames * (stereoIn ? 2 : 1));
				        std::ranges::generate(in, sample);
				        Mixed before{std::vector<StereoSample>(frames), std::vector<int32_t>(frames)};
				        std::ranges::generate(before.out, [&] { return StereoSample{sample(), sample()}; });
				        std::ranges::generate(before.reverb, sample);

				        Mixed mixed = before;
				        mixSound(in.data(), stereoIn, mixed.out, add, mixed.reverb.data(), levels);
				        furthest =
				            std::max(furthest, furthestApart(mixed, separately(in, stereoIn, add, levels, before)));
			        }
		        }
		        expect(furthest <= kMargin).to_equal(true);
	        });

	    it(
	        "can write a mono sound over itself, from the second half of the buffer", _ {
		        std::mt19937 random(2);
		        int64_t furthest = 0;
		        for (size_t frames = 1; frames <= kMaxFrames; frames++) {
			        std::vector<q31_t> in(frames);
			        std::ranges::generate(in, [&] { return static_cast<q31_t>(random()) >> 6; });
			        const OutputLevels levels{.volume = 1 << 26,
			                                  .volumeIncrement = 1000,
			                                  .reverbSend = 0,
			                                  .pan = false,
			                                  .panL = 0,
			                                  .panR = 0};
			        const Mixed nothing{std::vector<StereoSample>(frames), std::vector<int32_t>(frames)};

			        alignas(16) StereoSample buffer[kMaxFrames];
			        auto* const mono = reinterpret_cast<q31_t*>(buffer) + kMaxFrames;
			        const std::span stereo{buffer, frames};
			        auto look = [&](const std::vector<StereoSample>& expected) {
				        furthest =
				            std::max(furthest, furthestApart({{stereo.begin(), stereo.end()}, {}}, {expected, {}}));
			        };

			        std::ranges::copy(in, mono);
			        mixSound(mono, false, stereo, false, nullptr, levels);
			        look(separately(in, false, false, levels, nothing).out);

			        std::ranges::copy(in, mono);
			        deluge::dsp::spreadToStereo(mono, stereo);
			        std::vector<StereoSample> expected(frames);
			        std::ranges::transform(in, expected.begin(), StereoSample::fromMono);
			        look(expected);

			        std::ranges::copy(in, mono);
			        deluge::dsp::panToStereo(mono, false, stereo, 1 << 29, 1073741823);
			        std::ranges::transform(in, expected.begin(), [](q31_t s) {
				        return StereoSample{.l = multiply_32x32_rshift32(s, 1 << 29) << 2,
				                            .r = multiply_32x32_rshift32(s, 1073741823) << 2};
			        });
			        look(expected);
		        }
		        expect(furthest <= kMargin).to_equal(true);
	        });

	    it(
	        "adds a voice at its level, to within a rounding", _ {
		        std::mt19937 random(3);
		        double furthest = 0;
		        for (size_t frames = 1; frames <= kMaxFrames; frames++) {
			        for (int32_t repeat = 0; repeat < 20; repeat++) {
				        std::vector<q31_t> in(frames);
				        std::ranges::generate(in, [&] { return static_cast<q31_t>(random()) >> 2; });
				        std::vector<q31_t> before(frames);
				        std::ranges::generate(before, [&] { return static_cast<q31_t>(random()) >> 2; });
				        const auto from = static_cast<q31_t>(random() >> 1);
				        const auto to = static_cast<q31_t>(random() >> 1);
				        const q31_t increment = (to - from) / static_cast<q31_t>(frames);

				        // One more either side, which it must leave alone
				        std::vector<q31_t> out(frames + 2, 12345);
				        std::ranges::copy(before, out.begin() + 1);
				        deluge::dsp::addVoice(in.data(), std::span(out).subspan(1, frames), from, increment);
				        furthest =
				            std::max<double>(furthest, std::abs(out.front() - 12345) + std::abs(out.back() - 12345));
				        for (size_t i = 0; i < frames; i++) {
					        const double level = from + static_cast<double>(increment) * static_cast<double>(i + 1);
					        const double expected = before[i] + in[i] * level / 2147483648.0;
					        furthest = std::max(furthest, std::abs(out[i + 1] - expected));
				        }
			        }
		        }
		        expect(furthest < 1.5).to_equal(true);
	        });

	    it(
	        "adds no distortion to a voice", _ {
		        constexpr size_t kLength = 8192;
		        constexpr int32_t kCycles = 37;
		        std::vector<q31_t> sine(kLength);
		        for (size_t i = 0; i < kLength; i++) {
			        sine[i] = static_cast<q31_t>(std::lround(
			            (1 << 28) * std::sin(2 * std::numbers::pi * kCycles * static_cast<double>(i) / kLength)));
		        }
		        // From a loud voice to one 60 dB down, in renders of all lengths
		        for (int32_t level : {0x7FFFFFFF, 0x08000000, 0x00200000}) {
			        std::mt19937 random(4);
			        std::vector<q31_t> out(kLength);
			        for (size_t done = 0; done < kLength;) {
				        const size_t frames = std::min<size_t>(1 + random() % kMaxFrames, kLength - done);
				        deluge::dsp::addVoice(&sine[done], std::span(out).subspan(done, frames), level, 0);
				        done += frames;
			        }
			        // The rounding of a 32 bit sample is all there is: about 0.3 against the sine's peak
			        const double peak = (1 << 28) * (level / 2147483648.0);
			        expect(distortion(out, kCycles) < 20 * std::log10(1 / peak)).to_equal(true);
		        }
	        });

	    it(
	        "adds no distortion to a sound, panned or not", _ {
		        constexpr size_t kLength = 8192;
		        constexpr int32_t kCycles = 37;
		        std::vector<q31_t> sine(kLength);
		        for (size_t i = 0; i < kLength; i++) {
			        sine[i] = static_cast<q31_t>(std::lround(
			            (1 << 25) * std::sin(2 * std::numbers::pi * kCycles * static_cast<double>(i) / kLength)));
		        }
		        for (int32_t panL : {0, 1 << 29, 1073741823}) {
			        const OutputLevels levels{.volume = 1 << 27,
			                                  .volumeIncrement = 0,
			                                  .reverbSend = 1 << 29,
			                                  .pan = panL != 0,
			                                  .panL = panL,
			                                  .panR = 1073741823};
			        std::mt19937 random(5);
			        Mixed mixed{std::vector<StereoSample>(kLength), std::vector<int32_t>(kLength)};
			        for (size_t done = 0; done < kLength;) {
				        const size_t frames = std::min<size_t>(1 + random() % kMaxFrames, kLength - done);
				        mixSound(&sine[done], false, std::span(mixed.out).subspan(done, frames), true,
				                 &mixed.reverb[done], levels);
				        done += frames;
			        }
			        std::vector<q31_t> left(kLength);
			        std::vector<q31_t> right(kLength);
			        std::ranges::transform(mixed.out, left.begin(), &StereoSample::l);
			        std::ranges::transform(mixed.out, right.begin(), &StereoSample::r);
			        for (const std::vector<q31_t>& samples : {left, right, mixed.reverb}) {
				        expect(distortion(samples, kCycles) < -120).to_equal(true);
			        }
		        }
	        });
    });

} // namespace

CPPSPEC_SPEC(sound_output)
