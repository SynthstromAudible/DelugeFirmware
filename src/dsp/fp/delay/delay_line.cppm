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
/// @brief Delay lines over V (f32 or Pack<f32, N>) in owner-held memory: integer, linear and Hermite reads, writes, and
/// the Schroeder allpass, each lane with its own line and its own write index, in either of two layouts.
/// @details Heavily based on Mutable Instruments' code, copyright 2014 Emilie Gillet (MIT License): stmlib's DelayLine,
/// whose conventions these keep. A write stores at the write index, after which the owner moves the index back one
/// (@ref step_back); a read at delay d then reads index + d, so delay 1 is the last sample written. Indices and integer
/// delays are integers held in floats (below 2^23), so the index arithmetic is exact and a lane equals the scalar line
/// bit for bit. The line's length is a power of two; the line never allocates and never frees.
export module deluge.dsp.fp.delay:delay_line;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.vector;

export namespace deluge::dsp::fp::delay {

/// @brief How N lanes' lines share one storage.
enum class Layout : uint8_t {
	/// Lane l's line at data[l·(length + 3) + i], followed by 3 guard samples mirroring its first 3, so a Hermite
	/// read's
	/// four taps are always consecutive: one vector load per lane, then a transpose.
	CONTIGUOUS,
	/// Sample i of lane l at data[i·N + l]: a read is one gather per tap, a write one scatter.
	INTERLEAVED,
};

/// @brief A view of the owner's storage: every lane's line of @p length samples.
struct Line {
	f32* data = nullptr; ///< The storage, @ref storage_size floats.
	uint32_t length = 0; ///< Samples per lane's line: a power of two, at least 8.
};

/// The guard samples after each contiguous line.
inline constexpr uint32_t kGuard = 3;

/// @brief The lanes in V: 1 for f32, N for Pack<f32, N>.
template <class V>
[[nodiscard]] consteval std::size_t lanes_of() {
	if constexpr (std::same_as<V, f32>) {
		return 1;
	}
	else {
		return V::kLanes;
	}
}

/// @brief The floats an owner allocates for one line of @p length samples per lane of V in layout @p L.
template <Layout L, class V>
[[nodiscard]] constexpr std::size_t storage_size(uint32_t length) {
	if constexpr (L == Layout::CONTIGUOUS) {
		return lanes_of<V>() * (static_cast<std::size_t>(length) + kGuard);
	}
	else {
		return lanes_of<V>() * static_cast<std::size_t>(length);
	}
}

} // namespace deluge::dsp::fp::delay

namespace deluge::dsp::fp::delay::detail {
/// @p i reduced into [0, length), for @p i in [0, 3·length).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V wrap(const Line& line, V i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V length{static_cast<f32>(line.length)};
	i = select(i >= length, i - length, i);
	return select(i >= length, i - length, i);
}

/// Each lane's sample at index @p i of its own line.
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline V load_at(const Line& line, V i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if constexpr (L == Layout::CONTIGUOUS) {
		return gather(line.data, mul_add(i, lane_index<V>(), V{static_cast<f32>(line.length + kGuard)}));
	}
	else {
		return gather(line.data, mul_add(lane_index<V>(), i, V{static_cast<f32>(lanes_of<V>())}));
	}
}

/// Four consecutive samples of each lane's contiguous line from index @p first (whose guard samples keep them in
/// range): one vector load per lane, then a transpose into a pack per tap.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline std::array<V, 4> load_four_contiguous(const Line& line, V first) {
	constexpr std::size_t kN = lanes_of<V>();
	const std::size_t stride = line.length + kGuard;
	if constexpr (kN == 1) {
		const f32* p = line.data + static_cast<std::size_t>(first);
		return {p[0], p[1], p[2], p[3]};
	}
	else if constexpr (kN == 4) {
		std::array<V, 4> rows{};
		for (std::size_t l = 0; l < 4; ++l) {
			rows[l] = V::load(line.data + (l * stride) + static_cast<std::size_t>(first.get(l)));
		}
		transpose(rows); // rows[t] lane l = lane l's tap t
		return rows;
	}
	else {
		std::array<V, 2> low{};
		std::array<V, 2> high{};
		for (std::size_t l = 0; l < 2; ++l) {
			const f32* p = line.data + (l * stride) + static_cast<std::size_t>(first.get(l));
			low[l] = V::load(p);
			high[l] = V::load(p + 2);
		}
		transpose(low);
		transpose(high);
		return {low[0], low[1], high[0], high[1]};
	}
}
} // namespace deluge::dsp::fp::delay::detail

export namespace deluge::dsp::fp::delay {

/// @brief The write index after a write: one back, wrapping to length − 1.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V step_back(const Line& line, V write_index) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return select(write_index < V{1.f}, write_index + V{static_cast<f32>(line.length - 1)}, write_index - V{1.f});
}

/// @brief Stores each lane's @p x at its @p write_index (and, contiguous, at its guard mirror when the index is below
/// 3).
template <Layout L, class V>
[[gnu::always_inline]] inline void write(const Line& line, V write_index, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if constexpr (L == Layout::CONTIGUOUS) {
		constexpr std::size_t kN = lanes_of<V>();
		const std::size_t stride = line.length + kGuard;
		for (std::size_t l = 0; l < kN; ++l) {
			f32 value = 0.f;
			std::size_t i = 0;
			if constexpr (kN == 1) {
				value = x;
				i = static_cast<std::size_t>(write_index);
			}
			else {
				value = x.get(l);
				i = static_cast<std::size_t>(write_index.get(l));
			}
			deluge::contract::audit(i < line.length);
			f32* lane = line.data + (l * stride);
			lane[i] = value;
			if (i < kGuard) {
				lane[i + line.length] = value;
			}
		}
	}
	else {
		scatter(line.data, mul_add(lane_index<V>(), write_index, V{static_cast<f32>(lanes_of<V>())}), x);
	}
}

/// @brief Each lane's sample @p delay samples back (an integer, 1 = the last written, below length).
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline V read(const Line& line, V write_index, V delay) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return detail::load_at<L>(line, detail::wrap(line, write_index + delay));
}

/// @brief Each lane's sample @p delay samples back, linearly interpolated (stmlib's Read(float)); @p delay in
/// [0, length − 1).
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_linear(const Line& line, V write_index, V delay) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V integral = trunc_nonnegative(delay);
	const V fractional = delay - integral;
	const V i = detail::wrap(line, write_index + integral);
	const V a = detail::load_at<L>(line, i);
	const V b = detail::load_at<L>(line, detail::wrap(line, i + V{1.f}));
	return a + ((b - a) * fractional);
}

/// @brief As @ref read_linear, reading each tap older than @p oldest (the oldest age written, per lane) as 0: a line
/// whose owner never zeroed it, or a lane's line from an old note, is never heard, while the written tap of a read
/// straddling the oldest sample still is. An @p oldest of the line's length or more reads every tap.
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_linear_written(const Line& line, V write_index, V delay, V oldest) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V integral = trunc_nonnegative(delay);
	const V fractional = delay - integral;
	const V i = detail::wrap(line, write_index + integral);
	const V a = select(integral <= oldest, detail::load_at<L>(line, i), V{0.f});
	const V b = select(integral + V{1.f} <= oldest, detail::load_at<L>(line, detail::wrap(line, i + V{1.f})), V{0.f});
	return a + ((b - a) * fractional);
}

/// @brief Each lane's sample @p delay samples back, 4-tap Hermite-interpolated as stmlib's ReadHermite; @p delay in
/// [1, length − 3).
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_hermite(const Line& line, V write_index, V delay) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V integral = trunc_nonnegative(delay);
	const V f = delay - integral;
	// The first tap, one before the integral delay, kept non-negative by adding the length before wrapping.
	const V first = detail::wrap(line, (write_index + integral) + V{static_cast<f32>(line.length - 1)});
	V xm1{};
	V x0{};
	V x1{};
	V x2{};
	if constexpr (L == Layout::CONTIGUOUS) {
		const std::array<V, 4> taps = detail::load_four_contiguous(line, first);
		xm1 = taps[0];
		x0 = taps[1];
		x1 = taps[2];
		x2 = taps[3];
	}
	else {
		const V i0 = detail::wrap(line, first + V{1.f});
		const V i1 = detail::wrap(line, first + V{2.f});
		const V i2 = detail::wrap(line, first + V{3.f});
		xm1 = detail::load_at<L>(line, first);
		x0 = detail::load_at<L>(line, i0);
		x1 = detail::load_at<L>(line, i1);
		x2 = detail::load_at<L>(line, i2);
	}
	const V c = (x1 - xm1) * V{0.5f};
	const V v = x0 - x1;
	const V w = c + v;
	const V a = (w + v) + ((x2 - x0) * V{0.5f});
	const V b_neg = w + a;
	return ((((a * f) - b_neg) * f + c) * f) + x0;
}

/// @brief stmlib's Allpass: reads @p delay samples back (truncated to an integer, as stmlib's size_t delay is), writes
/// @p x + @p gain · read at the write index, and returns read − gain · written. The owner then steps the index back.
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline V allpass(const Line& line, V write_index, V x, V delay, V gain) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V r = read<L>(line, write_index, trunc_nonnegative(delay));
	const V w = x + (gain * r);
	write<L>(line, write_index, w);
	return r - (w * gain);
}

} // namespace deluge::dsp::fp::delay
