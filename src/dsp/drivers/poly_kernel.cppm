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
module;

#include <cassert>

/// @file
/// @brief poly_kernel: a float processor, generator or mixer kernel written once over its value type, so Poly and Bank
/// can step a copy per lane with each lane's own coefficients; set_lane and get_lane move one lane between a packed
/// struct and a scalar one.
export module deluge.dsp.drivers:poly_kernel;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;

namespace deluge::dsp::detail {
/// Whether @p T declares `fields`, a tuple of member pointers.
export template <class T>
concept declares_fields = requires { std::tuple_size_v<std::remove_cvref_t<decltype(T::fields)>>; };
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief A float processor, generator or mixer kernel whose coefficients and state are written over V (f32 or
/// Pack<f32, N>), with `fields` naming each V member, and whose step is a template over V.
/// @details `Coefficients` is `CoefficientsT<f32>` and `State` is `StateT<f32>`, as Mono and Linked read them. A
/// coefficient member that is not a V (the mode) is not a field: every lane of one Poly or Bank shares it. A `prepare`
/// the kernel declares is a template over V, so it runs on a packed state as on a scalar one. It declares no
/// `kLoopState`: Poly, Bank and a chain on packed lanes step a lane's whole State, as Mono steps a kernel without one.
/// A State of a kernel with runs may name what its step touches, `step_fields`: a loop then has those alone, and must
/// read and write no other field (debug builds fill the rest with NaN, so that a step that does shows it).
template <class K>
concept poly_kernel =
    (processor_kernel<K> || generator_kernel<K> || mixer_kernel<K>) && std::same_as<typename K::value_type, f32>
    && std::same_as<typename K::Coefficients, typename K::template CoefficientsT<f32>>
    && std::same_as<typename K::State, typename K::template StateT<f32>>
    && detail::declares_fields<typename K::template CoefficientsT<f32>>
    && detail::declares_fields<typename K::template CoefficientsT<Pack<f32, 4>>>
    && detail::declares_fields<typename K::template StateT<f32>>
    && detail::declares_fields<typename K::template StateT<Pack<f32, 4>>> && !has_context<K>
    && !detail::declares_loop_state<K>;

} // namespace deluge::dsp

namespace deluge::dsp::detail {
/// Whether @p T declares `step_fields`, a tuple of member pointers.
template <class T>
concept declares_step_fields = requires { std::tuple_size_v<std::remove_cvref_t<decltype(T::step_fields)>>; };

/// Whether @p T declares `step_fields`, or a struct among its fields does, at any depth.
template <class T>
inline constexpr bool kNamesStepFields = [] {
	if constexpr (declares_step_fields<T>) {
		return true;
	}
	else if constexpr (declares_fields<T>) {
		return std::apply(
		    [](auto... field) { return (kNamesStepFields<std::remove_cvref_t<decltype(T{}.*field)>> || ... || false); },
		    T::fields);
	}
	else {
		return false;
	}
}();

/// @brief A NaN in every lane of @p v, or in every value of a struct or array.
template <class S>
inline void poison_fields([[maybe_unused]] S& s) {
	constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
	if constexpr (std::same_as<S, f32>) {
		s = kNaN;
	}
	else if constexpr (requires { S::broadcast(kNaN); }) {
		s = S::broadcast(kNaN);
	}
	else if constexpr (declares_fields<S>) {
		std::apply([&](auto... field) { (poison_fields(s.*field), ...); }, S::fields);
	}
	else {
		for (auto& value : s) {
			poison_fields(value);
		}
	}
}

/// @brief A NaN in every f32 of @p s that its step does not name, in debug builds: what reads it shows.
template <class S>
inline void poison([[maybe_unused]] S& s) {
#ifndef NDEBUG
	if constexpr (kNamesStepFields<S>) {
		poison_fields(s);
	}
#endif
}

/// @brief What a step reads or writes of @p from, into @p to: the `step_fields` a State declares, at any depth of its
/// fields, or all of a State that declares none.
/// @details For a kernel with runs, whose `prepare_run` keeps much that its step does not touch: a wrapper's loop then
/// copies and writes back only what it steps.
export template <class S>
[[gnu::always_inline]] inline void copy_stepped(S& to, const S& from) {
	// Expanded here, not through std::apply: an out-of-line apply would take the loop's copy by address, and a loop
	// whose state copy escapes keeps it in memory, storing and reloading it every sample.
	if constexpr (declares_step_fields<S>) {
		[&]<std::size_t... I>(std::index_sequence<I...>) __attribute__((always_inline)) {
			((to.*std::get<I>(S::step_fields) = from.*std::get<I>(S::step_fields)), ...);
		}(std::make_index_sequence<std::tuple_size_v<std::remove_cvref_t<decltype(S::step_fields)>>>{});
	}
	else if constexpr (kNamesStepFields<S>) {
		[&]<std::size_t... I>(std::index_sequence<I...>) __attribute__((always_inline)) {
			(copy_stepped(to.*std::get<I>(S::fields), from.*std::get<I>(S::fields)), ...);
		}(std::make_index_sequence<std::tuple_size_v<std::remove_cvref_t<decltype(S::fields)>>>{});
	}
	else {
		to = from;
	}
}

/// @brief The loop's copy of @p from: what its step names, the rest poisoned in debug builds.
export template <class S>
[[nodiscard, gnu::always_inline]] inline S looped(const S& from) {
	S to{};
	poison(to);
	copy_stepped(to, from);
	return to;
}
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

template <class S, class P>
void set_lane(P& packed, std::size_t lane, const S& scalar);
template <class S, class P>
[[nodiscard]] S get_lane(const P& packed, std::size_t lane, S scalar = S{});

} // namespace deluge::dsp

namespace deluge::dsp::detail {
template <class S, class P, std::size_t... I>
void get_lane_at(const P& packed, std::size_t lane, S& scalar, std::index_sequence<I...> /*fields*/);
template <class S, class P>
requires declares_fields<S> && declares_fields<P>
void set_field(P& packed, std::size_t lane, const S& scalar);
template <class S, class P>
requires declares_fields<S> && declares_fields<P>
void get_field(const P& packed, std::size_t lane, S& scalar);

/// A V field: one lane.
template <class P>
requires requires(P p, const P cp, std::size_t l, f32 x) {
	p.set(l, x);
	{ cp.get(l) } -> std::same_as<f32>;
}
void set_field(P& packed, std::size_t lane, const f32& scalar) {
	packed.set(lane, scalar);
}
/// A u32 field (a phase, a table index): one lane, exactly.
template <class P>
requires requires(P p, const P cp, std::size_t l, uint32_t x) {
	p.set(l, x);
	{ cp.get(l) } -> std::same_as<uint32_t>;
}
void set_field(P& packed, std::size_t lane, const uint32_t& scalar) {
	packed.set(lane, scalar);
}
/// An array of fields: element by element.
template <class S, class P, std::size_t K>
void set_field(std::array<P, K>& packed, std::size_t lane, const std::array<S, K>& scalar) {
	for (std::size_t k = 0; k < K; ++k) {
		set_field(packed[k], lane, scalar[k]);
	}
}
/// A struct declaring its own fields: recurse.
template <class S, class P>
requires declares_fields<S> && declares_fields<P>
void set_field(P& packed, std::size_t lane, const S& scalar) {
	set_lane(packed, lane, scalar);
}

/// A V field: one lane.
template <class P>
requires requires(const P p, std::size_t l) {
	{ p.get(l) } -> std::same_as<f32>;
}
void get_field(const P& packed, std::size_t lane, f32& scalar) {
	scalar = packed.get(lane);
}
/// A u32 field: one lane, exactly.
template <class P>
requires requires(const P p, std::size_t l) {
	{ p.get(l) } -> std::same_as<uint32_t>;
}
void get_field(const P& packed, std::size_t lane, uint32_t& scalar) {
	scalar = packed.get(lane);
}
/// An array of fields: element by element.
template <class S, class P, std::size_t K>
void get_field(const std::array<P, K>& packed, std::size_t lane, std::array<S, K>& scalar) {
	for (std::size_t k = 0; k < K; ++k) {
		get_field(packed[k], lane, scalar[k]);
	}
}
/// A struct declaring its own fields: recurse, in place, so its members that are not fields keep their values.
template <class S, class P>
requires declares_fields<S> && declares_fields<P>
void get_field(const P& packed, std::size_t lane, S& scalar) {
	get_lane_at(packed, lane, scalar, std::make_index_sequence<std::tuple_size_v<decltype(S::fields)>>{});
}

template <class S, class P, std::size_t... I>
void set_lane_at(P& packed, std::size_t lane, const S& scalar, std::index_sequence<I...> /*fields*/) {
	static_assert(std::tuple_size_v<decltype(S::fields)> == std::tuple_size_v<decltype(P::fields)>,
	              "the scalar and packed structs name the same fields");
	(set_field(packed.*std::get<I>(P::fields), lane, scalar.*std::get<I>(S::fields)), ...);
}

template <class S, class P, std::size_t... I>
void get_lane_at(const P& packed, std::size_t lane, S& scalar, std::index_sequence<I...> /*fields*/) {
	static_assert(std::tuple_size_v<decltype(S::fields)> == std::tuple_size_v<decltype(P::fields)>,
	              "the scalar and packed structs name the same fields");
	(get_field(packed.*std::get<I>(P::fields), lane, scalar.*std::get<I>(S::fields)), ...);
}
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief Writes @p scalar's fields into lane @p lane of @p packed; members that are not fields are untouched.
/// @tparam S A struct over f32 (`CoefficientsT<f32>`, `StateT<f32>`).
/// @tparam P The same struct template over Pack<f32, N>, with its fields in the same order.
template <class S, class P>
void set_lane(P& packed, std::size_t lane, const S& scalar) {
	detail::set_lane_at(packed, lane, scalar, std::make_index_sequence<std::tuple_size_v<decltype(S::fields)>>{});
}

/// @brief Writes @p scalar into lane @p lane of @p packed, whatever its width: the whole of it for one lane (a Mono
/// bank's plain struct, @p lane 0), one f32 lane, or set_lane's fields.
template <class P, class S>
void place_lane(P& packed, std::size_t lane, const S& scalar) {
	if constexpr (std::same_as<P, S>) {
		assert(lane == 0);
		static_cast<void>(lane);
		packed = scalar;
	}
	else if constexpr (std::same_as<S, f32>) {
		packed.set(lane, scalar);
	}
	else {
		set_lane(packed, lane, scalar);
	}
}

/// @brief Lane @p lane of @p packed's fields, written over @p scalar: the fields, at every depth, are the lane's; the
/// members that are not fields (the modes) are @p scalar's, value-initialised by default.
template <class S, class P>
[[nodiscard]] S get_lane(const P& packed, std::size_t lane, S scalar) {
	detail::get_lane_at(packed, lane, scalar, std::make_index_sequence<std::tuple_size_v<decltype(S::fields)>>{});
	return scalar;
}

} // namespace deluge::dsp
