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
#pragma once

#include "dsp/stereo_pan.h"
#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// The last things done to every sound, in one pass over its buffer: the pan, the reverb send, the volume and adding it
// to what it plays into. It gives what the passes it replaces gave one after the other (pan, then
// ModControllableAudio::processReverbSendAndVolume(), then the add), to within a few roundings.

namespace deluge::dsp {

/// What mixSound() applies
struct OutputLevels {
	q31_t volume;          ///< Q4.27, stepped by the increment before each sample
	q31_t volumeIncrement; ///< a sample
	q31_t reverbSend;      ///< how much goes to the reverb, before the volume; 0 for none
	bool pan;              ///< whether to pan, by these
	int32_t panL;          ///< shouldDoPanning()'s amplitudes
	int32_t panR;
};

namespace detail {

// x * y / 2^31, four at a time. It only saturates when both are INT32_MIN, which no level here can be
[[gnu::always_inline]] inline Argon<int32_t> multiply(Argon<int32_t> x, Argon<int32_t> y) {
	return x.MultiplyFixedQMax(y);
}
[[gnu::always_inline]] inline q31_t multiply(q31_t x, q31_t y) {
	return static_cast<q31_t>((int64_t{x} * y) >> 31);
}

/// A level times one of shouldDoPanning()'s amplitudes, to which 2^30 is unity
constexpr q31_t panned(q31_t level, int32_t amplitude) {
	return static_cast<q31_t>((int64_t{level} * amplitude + (1 << 29)) >> 30);
}

/// A level that's stepped before each sample, taken four samples or one at a time. Unsigned, so that wrapping is
/// defined
class Ramp {
public:
	[[gnu::always_inline]] Ramp(q31_t level, q31_t increment)
	    : increment_(static_cast<uint32_t>(increment)), next_(static_cast<uint32_t>(level) + increment_),
	      four_{next_, next_ + increment_, next_ + 2 * increment_, next_ + 3 * increment_}, step_{4 * increment_} {}
	[[gnu::always_inline]] Argon<int32_t> nextFour() {
		const auto now = four_.template As<int32_t>();
		four_ = four_ + step_;
		return now;
	}
	/// To go on singly, after this many samples in fours
	[[gnu::always_inline]] void goSingly(size_t samples) { next_ += static_cast<uint32_t>(samples) * increment_; }
	[[gnu::always_inline]] q31_t nextOne() {
		const auto now = static_cast<q31_t>(next_);
		next_ += increment_;
		return now;
	}

private:
	uint32_t increment_;
	uint32_t next_;
	Argon<uint32_t> four_;
	Argon<uint32_t> step_;
};

// The pan goes on with the volume and the reverb send, so with it each side has its own of those
template <bool kStereoIn, bool kPan, bool kReverb, bool kAdd>
[[gnu::noinline]] void mixSound(const q31_t* in, StereoSample* out, int32_t* reverb, size_t frames,
                                const OutputLevels& levels) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	constexpr size_t kInChannels = kStereoIn ? 2 : 1;
	// Without a pan, only the left one's used
	auto forSide = [](q31_t level, int32_t amplitude) { return kPan ? panned(level, amplitude) : level; };
	Ramp volumeL{forSide(levels.volume, levels.panL), forSide(levels.volumeIncrement, levels.panL)};
	Ramp volumeR =
	    kPan ? Ramp{panned(levels.volume, levels.panR), panned(levels.volumeIncrement, levels.panR)} : volumeL;
	const q31_t sendL = kReverb ? forSide(levels.reverbSend, levels.panL) : 0;
	const q31_t sendR = kReverb ? forSide(levels.reverbSend, levels.panR) : 0;
	const q31_t sendMono = (sendL >> 1) + (sendR >> 1); // Half of both, as that could be more than fits

	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		Argon<int32_t> l;
		Argon<int32_t> r;
		if constexpr (kStereoIn) {
			auto [inL, inR] = Argon<int32_t>::LoadInterleaved<2>(in);
			l = inL;
			r = inR;
		}
		else {
			l = r = Argon<int32_t>::Load(in);
		}
		in += kLanes * kInChannels;

		if constexpr (kReverb) {
			Argon<int32_t> sent;
			if constexpr (kStereoIn) {
				sent = multiply(l, Argon<int32_t>{sendL}) + multiply(r, Argon<int32_t>{sendR});
			}
			else {
				sent = multiply(l, Argon<int32_t>{sendMono}).template ShiftLeft<1>();
			}
			(Argon<int32_t>::Load(reverb) + sent).StoreTo(reverb);
			reverb += kLanes;
		}

		const auto volume = volumeL.nextFour();
		l = multiply(l, volume).template ShiftLeft<4>();
		if constexpr (kPan) {
			r = multiply(r, volumeR.nextFour()).template ShiftLeft<4>();
		}
		else if constexpr (kStereoIn) {
			r = multiply(r, volume).template ShiftLeft<4>();
		}
		else {
			r = l;
		}

		auto* const to = &out[i].l;
		if constexpr (kAdd) {
			auto [outL, outR] = Argon<int32_t>::LoadInterleaved<2>(to);
			l = outL + l;
			r = outR + r;
		}
		argon::store_interleaved<2>(to, std::array<Argon<int32_t>, 2>{l, r});
	}

	volumeL.goSingly(i);
	volumeR.goSingly(i);
	for (; i < frames; i++) {
		q31_t l = in[0];
		q31_t r = in[kInChannels - 1];
		in += kInChannels;
		if constexpr (kReverb) {
			*reverb++ += kStereoIn ? multiply(l, sendL) + multiply(r, sendR) : multiply(l, sendMono) * 2;
		}
		const q31_t volume = volumeL.nextOne();
		l = multiply(l, volume) << 4;
		r = multiply(r, kPan ? volumeR.nextOne() : volume) << 4;
		if constexpr (kAdd) {
			out[i].addStereo(l, r);
		}
		else {
			out[i] = {.l = l, .r = r};
		}
	}
}

template <bool kStereoIn, bool kAdd>
[[gnu::always_inline]] inline void mixSound(const q31_t* in, StereoSample* out, int32_t* reverb, size_t frames,
                                            const OutputLevels& levels) {
	if (levels.pan) {
		levels.reverbSend != 0 ? mixSound<kStereoIn, true, true, kAdd>(in, out, reverb, frames, levels)
		                       : mixSound<kStereoIn, true, false, kAdd>(in, out, reverb, frames, levels);
	}
	else {
		levels.reverbSend != 0 ? mixSound<kStereoIn, false, true, kAdd>(in, out, reverb, frames, levels)
		                       : mixSound<kStereoIn, false, false, kAdd>(in, out, reverb, frames, levels);
	}
}

} // namespace detail

/// Mixes a sound, mono or interleaved stereo, into the output: pan, reverb send, volume, then added to what's there
/// (add) or written over it. A stereo input may be the output itself; a mono one may lie in the second half of a stereo
/// output (from out[frames / 2] or later), as each sample is read before it's written over.
inline void mixSound(const q31_t* in, bool stereoIn, std::span<StereoSample> out, bool add, int32_t* reverb,
                     const OutputLevels& levels) {
	const size_t frames = out.size();
	if (stereoIn) {
		add ? detail::mixSound<true, true>(in, out.data(), reverb, frames, levels)
		    : detail::mixSound<true, false>(in, out.data(), reverb, frames, levels);
	}
	else {
		add ? detail::mixSound<false, true>(in, out.data(), reverb, frames, levels)
		    : detail::mixSound<false, false>(in, out.data(), reverb, frames, levels);
	}
}

/// Spreads a mono buffer to stereo, for effects that need it so. The mono one may lie in the second half of the
/// stereo one, as for mixSound()
[[gnu::noinline]] inline void spreadToStereo(const q31_t* mono, std::span<StereoSample> stereo) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const size_t frames = stereo.size();
	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		const auto in = Argon<int32_t>::Load(mono + i);
		argon::store_interleaved<2>(&stereo[i].l, std::array<Argon<int32_t>, 2>{in, in});
	}
	for (; i < frames; i++) {
		stereo[i] = StereoSample::fromMono(mono[i]);
	}
}

/// Pans a buffer, mono or interleaved stereo, into a stereo one: itself, or as for spreadToStereo()
[[gnu::noinline]] inline void panToStereo(const q31_t* in, bool stereoIn, std::span<StereoSample> stereo,
                                          int32_t amplitudeL, int32_t amplitudeR) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const Argon<int32_t> panL{amplitudeL};
	const Argon<int32_t> panR{amplitudeR};
	const size_t frames = stereo.size();
	const size_t channels = stereoIn ? 2 : 1;
	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		Argon<int32_t> l;
		Argon<int32_t> r;
		if (stereoIn) {
			auto [inL, inR] = Argon<int32_t>::LoadInterleaved<2>(in + 2 * i);
			l = inL;
			r = inR;
		}
		else {
			l = r = Argon<int32_t>::Load(in + i);
		}
		l = detail::multiply(l, panL).ShiftLeft<1>();
		r = detail::multiply(r, panR).ShiftLeft<1>();
		argon::store_interleaved<2>(&stereo[i].l, std::array<Argon<int32_t>, 2>{l, r});
	}
	for (; i < frames; i++) {
		const q31_t l = in[channels * i];
		const q31_t r = in[channels * i + channels - 1];
		stereo[i] = {.l = detail::multiply(l, amplitudeL) << 1, .r = detail::multiply(r, amplitudeR) << 1};
	}
}

} // namespace deluge::dsp
