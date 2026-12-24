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

export module deluge.dsp.fixed.sample_read:native_quads;

import std.compat;
import argon;
import deluge.dsp.core;
import deluge.dsp.vector;
import :frame_source;

export namespace deluge::dsp::fixed::sample_read {

/// @file
/// @brief The native read's frames four at a time (R7): each sample its bytes at the top of a word, zeros below, as the
/// 32-bit read ending at its top byte masked by its depth gives it.
///
/// Every load is a byte form (vld1.8, vld3.8): a sample may start at any byte, and a wider lane load carries its
/// element's alignment, which faults at an odd address. A pass reads only the bytes of its own frames.

} // namespace deluge::dsp::fixed::sample_read

namespace deluge::dsp::fixed::sample_read::detail {

/// Lanes 3 to 0 of @p v. The reversal is kept apart from the shuffles either side of it (Opaque), or they fuse into
/// one the ARM backend lowers to single-lane moves through the core registers.
[[gnu::always_inline]] inline Argon<uint32_t> reversed4(Argon<uint32_t> v) {
	const Argon<uint32_t> r = v.Opaque().Reverse64bit();
	return Argon<uint32_t>::Combine(r.GetHigh(), r.GetLow());
}

/// One pass's words in memory order: four frames' (l0, r0), or for 8-, 16- and 24-bit mono eight frames' (l0 then l1).
struct NativeWords {
	Argon<uint32_t> l0, r0, l1;
};

template <int Depth, int Channels>
inline constexpr int32_t kNativePassFrames = (Channels == 1 && Depth != 4) ? 8 : 4;

/// Eight 24-bit samples' words from their low, middle and high byte planes: each `lo << 8 | mid << 16 | hi << 24`.
[[gnu::always_inline]] inline void words24(const std::array<ArgonHalf<uint8_t>, 3>& planes, Argon<uint32_t>& first,
                                           Argon<uint32_t>& second) {
	const std::array<ArgonHalf<uint8_t>, 2> low = ArgonHalf<uint8_t>{0}.ZipWith(planes[0]);
	const std::array<ArgonHalf<uint8_t>, 2> high = planes[1].ZipWith(planes[2]);
	const std::array<ArgonHalf<uint16_t>, 2> a = low[0].As<uint16_t>().ZipWith(high[0].As<uint16_t>());
	const std::array<ArgonHalf<uint16_t>, 2> b = low[1].As<uint16_t>().ZipWith(high[1].As<uint16_t>());
	first = Argon<uint32_t>::Combine(a[0].As<uint32_t>(), a[1].As<uint32_t>()).Opaque();
	second = Argon<uint32_t>::Combine(b[0].As<uint32_t>(), b[1].As<uint32_t>()).Opaque();
}

/// One pass of frames from @p at, the first sample byte of the pass's lowest frame in memory.
template <int Depth, int Channels>
[[gnu::always_inline]] inline NativeWords native_pass(const uint8_t* at) {
	NativeWords w{};
	if constexpr (Channels == 2) {
		Argon<uint32_t> first;
		Argon<uint32_t> second;
		if constexpr (Depth == 4) {
			first = Argon<uint8_t>::Load(at).As<uint32_t>();
			second = Argon<uint8_t>::Load(at + 16).As<uint32_t>();
		}
		else if constexpr (Depth == 3) {
			words24(ArgonHalf<uint8_t>::LoadInterleaved<3>(at), first, second);
		}
		else if constexpr (Depth == 2) {
			const Argon<uint16_t> h = Argon<uint8_t>::Load(at).As<uint16_t>();
			std::array<ArgonHalf<uint16_t>, 2> lr = h.GetLow().UnzipWith(h.GetHigh());
			w.l0 = lr[0].ShiftLeftLong<16>();
			w.r0 = lr[1].ShiftLeftLong<16>();
			return w;
		}
		else {
			ArgonHalf<uint8_t> b = ArgonHalf<uint8_t>::Load(at);
			const std::array<ArgonHalf<uint8_t>, 2> lr = b.UnzipWith(b);
			w.l0 = lr[0].Widen().GetLow().ShiftLeftLong<16>().ShiftLeft<8>();
			w.r0 = lr[1].Widen().GetLow().ShiftLeftLong<16>().ShiftLeft<8>();
			return w;
		}
		// Words alternate left and right: split them
		const std::array<Argon<uint32_t>, 2> lr = first.UnzipWith(second);
		w.l0 = lr[0];
		w.r0 = lr[1];
	}
	else if constexpr (Depth == 4) {
		w.l0 = Argon<uint8_t>::Load(at).As<uint32_t>();
	}
	else if constexpr (Depth == 3) {
		words24(ArgonHalf<uint8_t>::LoadInterleaved<3>(at), w.l0, w.l1);
	}
	else if constexpr (Depth == 2) {
		const Argon<uint16_t> h = Argon<uint8_t>::Load(at).As<uint16_t>();
		w.l0 = h.GetLow().ShiftLeftLong<16>();
		w.l1 = h.GetHigh().ShiftLeftLong<16>();
	}
	else {
		const Argon<uint16_t> h = ArgonHalf<uint8_t>::Load(at).Widen();
		w.l0 = h.GetLow().ShiftLeftLong<16>().ShiftLeft<8>();
		w.l1 = h.GetHigh().ShiftLeftLong<16>().ShiftLeft<8>();
	}
	return w;
}

[[gnu::always_inline]] inline QVec<31> as_samples(Argon<uint32_t> words) {
	// A masked word is the sample's word, read as Q31 as the native read reads it
	return QVec<31>::from_raw(words.As<int32_t>());
}

/// One pass's words into @p sink in play order: as they lie going forward, lanes and halves reversed going back.
template <int kPass, int Channels, class Sink>
[[gnu::always_inline]] inline void put_pass(const NativeWords& w, bool forward, Sink& sink) {
	if (forward) {
		sink.put(as_samples(w.l0), as_samples(Channels == 2 ? w.r0 : w.l0), 4);
		if constexpr (kPass == 8) {
			sink.put(as_samples(w.l1), as_samples(w.l1), 4);
		}
	}
	else if constexpr (kPass == 8) {
		sink.put(as_samples(reversed4(w.l1)), as_samples(reversed4(w.l1)), 4);
		sink.put(as_samples(reversed4(w.l0)), as_samples(reversed4(w.l0)), 4);
	}
	else {
		sink.put(as_samples(reversed4(w.l0)), as_samples(reversed4(Channels == 2 ? w.r0 : w.l0)), 4);
	}
}

/// Frames @p k to @p frames − 1 of @p run, a word each through the scalar read's masked 32-bit read, mixed one at a
/// time in core registers.
template <int Depth, int Channels, class Sink>
void native_tail(const FrameRun& run, int32_t k, int32_t frames, Sink& sink) {
	// The native read is word arithmetic (R7), a sample's bytes masked from a word, so these crossings are those words
	constexpr uint32_t kMask = 0xFFFF'FFFFU << (32 - (8 * Depth));
	for (; k < frames; k++) {
		const std::byte* at = run.first + (static_cast<std::ptrdiff_t>(k) * run.stride);
		uint32_t l = 0;
		uint32_t r = 0;
		std::memcpy(&l, at, sizeof l);
		if constexpr (Channels == 2) {
			std::memcpy(&r, at + Depth, sizeof r);
		}
		sink.put_one(Q<31>::from_raw(static_cast<int32_t>(l & kMask)),
		             Q<31>::from_raw(static_cast<int32_t>(r & kMask)));
	}
}

template <int Depth, int Channels, class Sink>
void native_as(const FrameRun& run, int32_t frames, Sink& sink) {
	constexpr int32_t kPass = kNativePassFrames<Depth, Channels>;
	const auto* origin = reinterpret_cast<const uint8_t*>(run.first);
	const bool forward = run.stride > 0;
	// Frame k's first sample byte: its 32-bit read's origin plus the bytes below its top
	auto sample = [&] [[gnu::always_inline]] (int32_t k) {
		return origin + (static_cast<std::ptrdiff_t>(k) * run.stride) + 4 - Depth;
	};
	int32_t k = 0;
	// Two passes' loads ahead of their mixes, so one's latencies fill with the other's work
	for (; k + (2 * kPass) <= frames; k += 2 * kPass) {
		const NativeWords a = native_pass<Depth, Channels>(sample(forward ? k : k + kPass - 1));
		const NativeWords b = native_pass<Depth, Channels>(sample(forward ? k + kPass : k + (2 * kPass) - 1));
		put_pass<kPass, Channels>(a, forward, sink);
		put_pass<kPass, Channels>(b, forward, sink);
	}
	for (; k + kPass <= frames; k += kPass) {
		put_pass<kPass, Channels>(native_pass<Depth, Channels>(sample(forward ? k : k + kPass - 1)), forward, sink);
	}
	native_tail<Depth, Channels>(run, k, frames, sink);
}

} // namespace deluge::dsp::fixed::sample_read::detail

export namespace deluge::dsp::fixed::sample_read {

/// @brief Mixes @p frames native frames of @p run, from its first, into @p sink four at a time
/// (`sink.put(l, r, count)`; @p r repeats @p l for a mono run).
template <int Channels, class Sink>
void native_quads(const FrameRun& run, int32_t frames, Sink& sink) {
	switch (run.byte_depth) {
	case 1:
		detail::native_as<1, Channels>(run, frames, sink);
		break;
	case 2:
		detail::native_as<2, Channels>(run, frames, sink);
		break;
	case 3:
		detail::native_as<3, Channels>(run, frames, sink);
		break;
	default:
		detail::native_as<4, Channels>(run, frames, sink);
		break;
	}
}

} // namespace deluge::dsp::fixed::sample_read
