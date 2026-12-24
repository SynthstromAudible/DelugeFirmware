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
/// @brief fp::AllpassHalfbandDecimator: 2× to 1× through a two-path polyphase allpass half-band.
export module deluge.dsp.fp.filter:allpass_halfband;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.vector;

export namespace deluge::dsp::fp {

/// @brief An allpass half-band's coefficients, in the order the two paths take them: even indices on the newer input's
/// path, odd on the older's.
/// @details De Soras' elliptic design (hiir's PolyphaseIir2Designer) at a transition of 0.1 of the input rate: the
/// passband to 0.2, the stopband from 0.3. Each path is a cascade of first-order sections in z⁻¹ at the output rate,
/// `(c + z⁻¹) / (1 + c·z⁻¹)`; the output is their mean, so the passband's ripple is the stopband's leak squared.
/// Stopband with f32 coefficients: 4 coefficients −70.0 dB, 5 −86.9 dB, 6 −103.8 dB.
template <std::size_t N>
inline constexpr std::array<f32, N> kAllpassHalfbandCoefs = [] {
	static_assert(N == 4 || N == 5 || N == 6, "no design for this many coefficients");
	if constexpr (N == 4) {
		return std::array<f32, 4>{7.986642420e-02f, 2.838293314e-01f, 5.453236699e-01f, 8.344119191e-01f};
	}
	else if constexpr (N == 5) {
		return std::array<f32, 5>{5.423077941e-02f, 1.996995807e-01f, 3.987969756e-01f, 6.210968494e-01f,
		                          8.629178405e-01f};
	}
	else {
		return std::array<f32, 6>{3.915159777e-02f, 1.473771185e-01f, 3.026468456e-01f,
		                          4.824685454e-01f, 6.746159196e-01f, 8.830050230e-01f};
	}
}();

/// @brief A decimator's carried state: each section's last input, and the last two outputs (the next sections' last
/// inputs). AllpassHalfbandStateT{} is silence.
template <class V, std::size_t N>
struct AllpassHalfbandStateT {
	std::array<V, N + 2> mem{}; ///< mem[i]: section i's last input; mem[i + 2]: its last output.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&AllpassHalfbandStateT::mem};
};

} // namespace deluge::dsp::fp

namespace deluge::dsp::fp::detail {
/// The scalar decimator with its two paths as the two lanes of one pack: sections i and i + 1 are on different paths,
/// so a pair of them is one two-lane step, and the paths' serial chains run side by side. Each lane takes the scalar
/// arithmetic as written, so the result is the one-path-at-a-time form's bit for bit.
template <std::size_t N>
void allpass_halfband_decimate_paired(std::array<f32, N + 2>& state, std::span<const f32> in, std::span<f32> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = Pack<f32, 2>;
	constexpr std::size_t kPairs = N / 2;
	constexpr const std::array<f32, N>& kCoefs = kAllpassHalfbandCoefs<N>;
	std::array<P, kPairs> coef;
	std::array<P, kPairs + 1> mem; // mem[j]: sections 2j and 2j + 1's last inputs, lane 0 the newer path's.
	for (std::size_t j = 0; j < kPairs; ++j) {
		coef[j] = P::load(kCoefs.data() + (2 * j));
	}
	for (std::size_t j = 0; j <= kPairs; ++j) {
		mem[j] = P::load(state.data() + (2 * j));
	}
	f32 tail_out = 0.f; // the odd section N − 1's last output, state[N + 1]; its last input is mem[kPairs]'s lane 0
	if constexpr (N % 2 == 1) {
		tail_out = state[N + 1];
	}
	for (std::size_t m = 0; m < out.size(); ++m) {
		P x;
		x.set(0, in[(2 * m) + 1]);
		x.set(1, in[2 * m]);
		for (std::size_t j = 0; j < kPairs; ++j) {
			const P next = mul_add(mem[j], x - mem[j + 1], coef[j]);
			mem[j] = x;
			x = next;
		}
		if constexpr (N % 2 == 1) {
			const f32 last_in = mem[kPairs].get(0);
			mem[kPairs] = x;
			tail_out = mul_add(last_in, x.get(0) - tail_out, kCoefs[N - 1]);
			x.set(0, tail_out);
		}
		else {
			mem[kPairs] = x;
		}
		out[m] = (x.get(0) + x.get(1)) * 0.5f;
	}
	for (std::size_t j = 0; j <= kPairs; ++j) {
		mem[j].store(state.data() + (2 * j));
	}
	if constexpr (N % 2 == 1) {
		state[N + 1] = tail_out;
	}
}
} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// @brief @p in decimated into @p out, @p state carried: one output for every two inputs, the newer of each pair
/// through one path and the older through the other.
/// @details Section i takes `y = (x − y₋₁)·c + x₋₁`. The order is fixed, so each lane's result is the scalar's bit for
/// bit, and a signal decimated in blocks of any sizes gives the same output as in one block.
/// @pre `in.size() == 2 * out.size()`.
template <class V, std::size_t N>
void allpass_halfband_decimate(AllpassHalfbandStateT<V, N>& state, std::span<const V> in, std::span<V> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	deluge::contract::audit(in.size() == 2 * out.size());
	if constexpr (std::same_as<V, f32>) {
		detail::allpass_halfband_decimate_paired<N>(state.mem, in, out);
		return;
	}
	constexpr const std::array<f32, N>& kCoefs = kAllpassHalfbandCoefs<N>;
	std::array<V, N + 2> mem = state.mem;
	for (std::size_t m = 0; m < out.size(); ++m) {
		V newer = in[(2 * m) + 1];
		V older = in[2 * m];
		std::size_t i = 0;
		for (; i + 1 < N; i += 2) {
			const V next_newer = mul_add(mem[i], newer - mem[i + 2], V{kCoefs[i]});
			const V next_older = mul_add(mem[i + 1], older - mem[i + 3], V{kCoefs[i + 1]});
			mem[i] = newer;
			mem[i + 1] = older;
			newer = next_newer;
			older = next_older;
		}
		// Section j's output is mem[j + 2]: the paths' last sections are N − 2 and N − 1, whichever path each is on.
		if constexpr (N % 2 == 1) {
			const V next_newer = mul_add(mem[i], newer - mem[i + 2], V{kCoefs[i]});
			mem[i] = newer;
			newer = next_newer;
			mem[N] = older;
			mem[N + 1] = newer;
		}
		else {
			mem[N] = newer;
			mem[N + 1] = older;
		}
		out[m] = (newer + older) * V{0.5f};
	}
	state.mem = mem;
}

/// @brief allpass_halfband_decimate over its own state.
/// @tparam V f32, or Pack<f32, N> for one stream per lane.
/// @tparam N The coefficients: 4, 5 or 6.
template <class V, std::size_t N>
class AllpassHalfbandDecimator {
public:
	/// @brief Silence in the sections.
	void reset() { state_ = AllpassHalfbandStateT<V, N>{}; }
	/// @brief @p in decimated into @p out.
	/// @pre `in.size() == 2 * out.size()`.
	void decimate(std::span<const V> in, std::span<V> out) { allpass_halfband_decimate(state_, in, out); }

private:
	AllpassHalfbandStateT<V, N> state_{};
};

} // namespace deluge::dsp::fp
