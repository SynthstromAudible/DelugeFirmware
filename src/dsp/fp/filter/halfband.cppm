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
/// @brief fp::HalfbandDecimator: 2× to 1× through a 47-tap half-band FIR.
export module deluge.dsp.fp.filter:halfband;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.vector;

export namespace deluge::dsp::fp {

/// @brief The half-band filter's side taps: tap k sits at ±(2k + 1) from the centre, whose tap is 0.5; the even
/// offsets are zero.
/// @details Equiripple by the half-length method: a 24-tap Parks–McClellan low-pass with passband [0, 0.4] whose taps,
/// halved, sit on the odd offsets, normalised to unity at DC. With f32 taps: stopband ≤ −75 dB from 0.3 of the input
/// rate, passband ripple ≤ 0.0016 dB to 0.2.
inline constexpr std::array<f32, 12> kHalfbandTaps{
    3.165122867e-01f, -1.006749123e-01f, 5.495452881e-02f, -3.398614749e-02f, 2.171720751e-02f, -1.379114948e-02f,
    8.501125500e-03f, -4.989150446e-03f, 2.729662694e-03f, -1.352346851e-03f, 5.768256960e-04f, -1.979254739e-04f};
/// @brief The filter's length in input samples.
inline constexpr std::size_t kHalfbandLength = (4 * kHalfbandTaps.size()) - 1;

/// @brief The inputs before a window's newest: its other kHalfbandLength − 1.
inline constexpr std::size_t kHalfbandHistory = kHalfbandLength - 1;

/// @brief A decimator's carried state: the last kHalfbandHistory inputs. HalfbandStateT{} is silence.
template <class V>
struct HalfbandStateT {
	std::array<V, kHalfbandHistory> history{}; ///< Oldest first.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&HalfbandStateT::history};
};

/// @brief One output from the kHalfbandLength inputs at @p x, oldest first.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V halfband_window(const V* x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	static_assert(kHalfbandTaps.size() % 3 == 0);
	constexpr std::size_t kCentre = kHalfbandLength / 2;
	V a = x[kCentre] * V{0.5f};
	V b{0.f};
	V c{0.f};
	for (std::size_t k = 0; k < kHalfbandTaps.size(); k += 3) {
		a = mul_add(a, x[kCentre - ((2 * k) + 1)] + x[kCentre + ((2 * k) + 1)], V{kHalfbandTaps[k]});
		b = mul_add(b, x[kCentre - ((2 * k) + 3)] + x[kCentre + ((2 * k) + 3)], V{kHalfbandTaps[k + 1]});
		c = mul_add(c, x[kCentre - ((2 * k) + 5)] + x[kCentre + ((2 * k) + 5)], V{kHalfbandTaps[k + 2]});
	}
	return (a + b) + c;
}

} // namespace deluge::dsp::fp

namespace deluge::dsp::fp::detail {
/// Outputs from the windows at @p x, @p x + 2, …, one per element of @p out. A scalar takes them two at a time: a
/// pair's windows share all but two of their loads, and its two independent chains fill each other's latency. A pack
/// takes them one at a time, since a pair's windows and the twelve tap vectors do not fit its sixteen q registers.
template <class V>
[[gnu::always_inline]] inline void halfband_windows(const V* x, std::span<V> out) {
	std::size_t m = 0;
	if constexpr (std::same_as<V, f32>) {
		for (; m + 1 < out.size(); m += 2) {
			const V first = halfband_window(x + (2 * m));
			const V second = halfband_window(x + (2 * m) + 2);
			out[m] = first;
			out[m + 1] = second;
		}
	}
	for (; m < out.size(); ++m) {
		out[m] = halfband_window(x + (2 * m));
	}
}
} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// @brief @p in decimated into @p out, @p state carried: one output for every two inputs, low-passed at a quarter of
/// the input rate. @p stitched is scratch of at least 2 · kHalfbandHistory.
/// @details **Windows in place.** Each output reads its kHalfbandLength inputs where they lie: in the block, or for a
/// block's first outputs, whose windows reach back into the block before, in a stitched copy of the previous block's
/// last inputs and this block's first. Nothing is written per input; the history is copied once per block.
/// **Three sums.** The taps split round-robin across three partial sums, added at the end, so no output waits on one
/// long multiply-add chain. **Pairs.** The scalar computes outputs two at a time, each as it would be alone. The order
/// is fixed, so each lane's result is the scalar's bit for bit, and a signal decimated in blocks of any sizes gives the
/// same output as in one block.
/// @pre `in.size() == 2 * out.size()`.
template <class V>
void halfband_decimate(HalfbandStateT<V>& state, std::span<V> stitched, std::span<const V> in, std::span<V> out) {
	deluge::contract::audit(in.size() == 2 * out.size());
	deluge::contract::audit(stitched.size() >= 2 * kHalfbandHistory);
	// Output m's window is inputs 2m + 1 − kHalfbandHistory … 2m + 1 of this block; it reaches before the block while
	// 2m + 1 < kHalfbandHistory, and those windows read the stitched copy, offset by kHalfbandHistory.
	const std::size_t head = std::min(in.size(), kHalfbandHistory);
	std::copy(state.history.begin(), state.history.end(), stitched.begin());
	std::copy_n(in.begin(), head, stitched.begin() + kHalfbandHistory);
	const std::size_t stitched_outputs = std::min(out.size(), kHalfbandHistory / 2);
	detail::halfband_windows(stitched.data() + 1, out.first(stitched_outputs));
	if (out.size() > stitched_outputs) {
		detail::halfband_windows(in.data() + (2 * stitched_outputs) + 1 - kHalfbandHistory,
		                         out.subspan(stitched_outputs));
	}
	// The history is the last kHalfbandHistory inputs: from the block, or for a short block, the stitched copy's tail.
	if (in.size() >= kHalfbandHistory) {
		std::copy(in.end() - kHalfbandHistory, in.end(), state.history.begin());
	}
	else {
		std::copy_n(stitched.begin() + in.size(), kHalfbandHistory, state.history.begin());
	}
}

/// @brief halfband_decimate over its own state and scratch.
/// @tparam V f32, or Pack<f32, N> for one stream per lane.
template <class V>
class HalfbandDecimator {
public:
	/// @brief The filter's group delay, in input samples.
	static constexpr std::size_t kInputDelay = kHalfbandLength / 2;

	/// @brief Silence in the history.
	void reset() { state_ = HalfbandStateT<V>{}; }

	/// @brief @p in decimated into @p out.
	/// @pre `in.size() == 2 * out.size()`.
	void decimate(std::span<const V> in, std::span<V> out) {
		halfband_decimate(state_, std::span<V>{stitched_}, in, out);
	}

private:
	HalfbandStateT<V> state_{};
	std::array<V, 2 * kHalfbandHistory> stitched_{};
};

} // namespace deluge::dsp::fp
