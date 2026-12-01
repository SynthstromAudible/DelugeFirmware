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
#pragma once

#include <argon.hpp>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

/// @file
/// @brief What an oscillator core is: a wave written as a pure function of its phase and three params.
///
/// A core only describes its wave. It never sees a warp, a block, a voice or a buffer: the driver (driver.h) hands it
/// lanes of phases and params and does everything else, the band limiting included. So a core works under every warp,
/// and a new core needs no change anywhere but its row (rows.h).
///
/// Everything inside the oscillators is float, a full-scale wave peaking at ±1. Phases are UQ32: one cycle is 2^32.
///
/// Writing a core that's fast on the A9:
///  - Write evaluate() once, as a template on the vector V (OscillatorCore), so the driver can run it 8 samples at a
///    time. The A9's NEON unit issues in order and a float step takes 6 to 10 cycles, so a chain of steps on 4 samples
///    mostly waits; Pair keeps two chains side by side. That halves a polynomial's cycles: it isn't something GCC does.
///  - Keep the chain short where it's free: work out per block what can be (Coeffs), and broadcast constants with
///    V{...} or from a loaded vector's lanes (load_here()) rather than holding many vector constants.
///  - Don't name bundles of vectors (a struct of them, or a returned pair) in the hot path: GCC keeps them in memory,
///    a store or two every pass. Lanes is a phase and a pointer for that reason.
///  - Check with llvm-mca's Cortex-A9 model, not the emulator: delugemu counts instructions at a flat rate and can't
///  see
///    the waits. (llvm-mca -mtriple=armv7a-none-eabi -mcpu=cortex-a9 -mattr=+neon on the loop's instructions; the
///    numbers in these comments come from it.) tests/spec/va_fusion_spec.cpp checks the fused paths' output.
namespace deluge::dsp::fixed::analog {

/// The longest block the oscillators render
inline constexpr size_t kMaxBlock = 128;

/// Two vectors: 8 consecutive samples, for a core written once for 4 samples or 8 (OscillatorCore).
///
/// Every operation does its first half then, straight away, its second, so each step's two halves are independent and
/// side by side. That's what makes 8 at a time faster than 4 twice: the A9's NEON unit issues in order, and a float
/// step takes 6 to 10 cycles to finish, so one vector's chain of steps (a polynomial, say) spends most of its time
/// waiting for the step before. Two chains side by side fill those waits: a sine went from 57 to 30 cycles per 4
/// samples on llvm-mca's Cortex-A9 model. GCC won't interleave two separate chains itself (unrolled, it lays them end
/// to end), so it's done here, in the source.
///
/// It has the Argon methods the cores use, each the same call on both halves. A core needing another adds it here the
/// same way: an operation on two halves one after the other (a.f(), then b.f()), never a 4-sample helper run twice,
/// which would put the chains end to end again.
template <class A>
struct Pair {
	A a; ///< Samples i to i + 3
	A b; ///< Samples i + 4 to i + 7

	Pair(A first, A second) : a{first}, b{second} {}
	/// A scalar, or a lane of another vector, in all 8
	template <class S>
	requires(!std::is_same_v<std::remove_cvref_t<S>, A>)
	explicit Pair(S value) : a{value}, b{value} {}

	template <class T>
	static Pair Load(const T* eight) {
		return {A::Load(eight), A::Load(eight + 4)};
	}
	template <class T>
	void StoreTo(T* eight) const {
		a.StoreTo(eight);
		b.StoreTo(eight + 4);
	}

	friend Pair operator+(Pair x, Pair y) { return {x.a + y.a, x.b + y.b}; }
	friend Pair operator-(Pair x, Pair y) { return {x.a - y.a, x.b - y.b}; }
	friend Pair operator*(Pair x, Pair y) { return {x.a * y.a, x.b * y.b}; }
	template <class S>
	requires std::is_arithmetic_v<S>
	friend Pair operator*(Pair x, S scalar) {
		return {x.a * scalar, x.b * scalar};
	}
	auto operator<(Pair y) const { return Pair<decltype(a < y.a)>{a < y.a, b < y.b}; }
	auto operator>(Pair y) const { return Pair<decltype(a > y.a)>{a > y.a, b > y.b}; }
	auto operator>=(Pair y) const { return Pair<decltype(a >= y.a)>{a >= y.a, b >= y.b}; }

	/// this + x · y
	[[nodiscard]] Pair MultiplyAdd(Pair x, Pair y) const { return {a.MultiplyAdd(x.a, y.a), b.MultiplyAdd(x.b, y.b)}; }
	/// this + x · c, with c a scalar or a lane of another vector
	template <class C>
	requires(!std::is_same_v<std::remove_cvref_t<C>, Pair>)
	[[nodiscard]] Pair MultiplyAdd(Pair x, C c) const {
		return {a.MultiplyAdd(x.a, c), b.MultiplyAdd(x.b, c)};
	}
	/// this · c, with c a lane of another vector
	template <class C>
	requires(!std::is_same_v<std::remove_cvref_t<C>, Pair>)
	[[nodiscard]] Pair Multiply(C c) const {
		return {a.Multiply(c), b.Multiply(c)};
	}
	[[nodiscard]] Pair Absolute() const { return {a.Absolute(), b.Absolute()}; }
	[[nodiscard]] Pair Min(Pair y) const { return {a.Min(y.a), b.Min(y.b)}; }
	[[nodiscard]] Pair Max(Pair y) const { return {a.Max(y.a), b.Max(y.b)}; }

	/// For a mask (a comparison's result, or an unsigned vector): @p if_true where it's set, else @p if_false
	template <class X>
	[[nodiscard]] Pair<X> Select(Pair<X> if_true, Pair<X> if_false) const {
		return {a.Select(if_true.a, if_false.a), b.Select(if_true.b, if_false.b)};
	}
	template <class X>
	[[nodiscard]] Pair<X> BitwiseSelect(Pair<X> if_true, Pair<X> if_false) const {
		return {a.BitwiseSelect(if_true.a, if_false.a), b.BitwiseSelect(if_true.b, if_false.b)};
	}

	template <class U>
	[[nodiscard]] auto As() const {
		return Pair<decltype(a.template As<U>())>{a.template As<U>(), b.template As<U>()};
	}
	template <class U>
	[[nodiscard]] auto ConvertTo() const {
		return Pair<decltype(a.template ConvertTo<U>())>{a.template ConvertTo<U>(), b.template ConvertTo<U>()};
	}
	template <class U, int kFractionBits>
	[[nodiscard]] auto ConvertTo() const {
		using Half = decltype(a.template ConvertTo<U, kFractionBits>());
		return Pair<Half>{a.template ConvertTo<U, kFractionBits>(), b.template ConvertTo<U, kFractionBits>()};
	}
	template <int kBits>
	[[nodiscard]] Pair ShiftLeft() const {
		return {a.template ShiftLeft<kBits>(), b.template ShiftLeft<kBits>()};
	}
};

/// 4 samples (one Argon vector) and 8 (a Pair of them): the two widths a core is evaluated at
template <class T>
using Vec4 = Argon<T>;
template <class T>
using Vec8 = Pair<Argon<T>>;

namespace core_internal {
template <class V, class T>
struct Rebind;
template <class X, class T>
struct Rebind<Argon<X>, T> {
	using type = Argon<T>;
};
template <class A, class T>
struct Rebind<Pair<A>, T> {
	using type = Pair<typename Rebind<A, T>::type>;
};
} // namespace core_internal

/// The vector of @p T as wide as @p V: Argon<T> for Vec4, Vec8<T> for Vec8
template <class V, class T>
using VecLike = typename core_internal::Rebind<V, T>::type;
/// The phases for samples as wide as @p V (UQ32)
template <class V>
using UintOf = VecLike<V, uint32_t>;

/// One block's params, each as where it starts and where it ends: the driver ramps them linearly across the block
struct BlockParams {
	struct Ramp {
		float start;
		float end;

		/// Whether it's 0 all block (either zero, + or −). Tested as bits in the core registers: a float compare has to
		/// wait for the VFP's flags (vmrs), which holds the A9 up, and these are asked several times a block
		[[nodiscard]] bool is_zero() const {
			return ((std::bit_cast<uint32_t>(start) | std::bit_cast<uint32_t>(end)) << 1) == 0;
		}
	};
	Ramp timbre;
	Ramp colour;
	Ramp shape;
};

/// One param ramped across a block: sample k's value is start + (k + 1) · per_sample
class ParamRamp {
public:
	/// @param per_n 1 / the block's length
	ParamRamp(BlockParams::Ramp ramp, float per_n) : start_{ramp.start}, per_sample_{(ramp.end - ramp.start) * per_n} {}

	/// Sample @p k's value
	[[nodiscard]] float at(int32_t k) const { return start_ + (per_sample_ * static_cast<float>(k + 1)); }

	/// Lanes of values: sample @p first's, then each lane @p stride samples on (1, consecutive samples; 0, every lane
	/// at @p first's)
	template <class V>
	[[nodiscard]] V lanes(int32_t first, int32_t stride) const {
		const float step = per_sample_ * static_cast<float>(stride);
		const Argon<float> four = Argon<float>{at(first)}.MultiplyAdd(Argon<float>{0.f, 1.f, 2.f, 3.f}, step);
		if constexpr (std::is_same_v<V, Argon<float>>) {
			return four;
		}
		else {
			return V{four, four + Argon<float>{step * 4.f}};
		}
	}

	/// Walks the ramp 4 samples at a time (the feedback amount)
	class Cursor {
	public:
		explicit Cursor(const ParamRamp& ramp)
		    : value_{Argon<float>{ramp.start_}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, ramp.per_sample_)},
		      step_{ramp.per_sample_ * 4.f} {}
		/// The next 4 samples' values
		[[nodiscard]] Argon<float> lanes() const { return value_; }
		void advance() { value_ = value_ + step_; }

	private:
		Argon<float> value_;
		Argon<float> step_;
	};
	[[nodiscard]] Cursor cursor() const { return Cursor{*this}; }

	/// The same ramp from sample @p first on, as if that were sample 0
	[[nodiscard]] ParamRamp from(int32_t first) const {
		ParamRamp later = *this;
		later.start_ = at(first - 1);
		return later;
	}

private:
	float start_;
	float per_sample_;
};

template <class V = Vec4<float>>
struct Lanes;

/// The three params' ramps across a block
class ParamRamps {
public:
	/// @param per_n 1 / the block's length
	ParamRamps(const BlockParams& params, float per_n)
	    : timbre{params.timbre, per_n}, colour{params.colour, per_n}, shape{params.shape, per_n}, per_n_{per_n} {}

	/// 1 / the block's length
	[[nodiscard]] float per_n() const { return per_n_; }

	/// The ramps over samples @p first to @p end − 1 only, as if they were a block of their own (a synced unit's
	/// stretch between restarts)
	[[nodiscard]] ParamRamps part(int32_t first, int32_t end) const {
		ParamRamps part = *this;
		part.timbre = timbre.from(first);
		part.colour = colour.from(first);
		part.shape = shape.from(first);
		part.per_n_ = 1.f / static_cast<float>(end - first);
		return part;
	}

	/// Lanes for the samples from @p first on, read at @p phase
	template <class V = Vec4<float>>
	[[nodiscard]] Lanes<V> lanes(UintOf<V> phase, int32_t first) const;
	/// Lanes all at sample @p k's params, each read at its lane of @p phase (the driver measuring an edge)
	[[nodiscard]] Lanes<> lanes_at(Argon<uint32_t> phase, int32_t k) const;

	ParamRamp timbre;
	ParamRamp colour;
	ParamRamp shape;

private:
	float per_n_;
};

/// What a core reads for 4 consecutive samples (@p V Vec4<float>) or 8 (Vec8<float>): the phase each is read at, and
/// the params, worked out only if the core asks for them. (Not as vectors of their own: a bundle of vectors gets kept
/// in memory by GCC, a store or two every pass, read or not.)
template <class V>
struct Lanes {
	UintOf<V> phase; ///< Where each sample's read, after any warp: UQ32
	const ParamRamps* ramps;
	int32_t first;  ///< The block's sample in lane 0
	int32_t stride; ///< 1: the lanes are consecutive samples; 0: every lane has sample `first`'s params

	/// The three params at each lane's sample, about ±1
	[[nodiscard]] V timbre() const { return ramps->timbre.template lanes<V>(first, stride); }
	[[nodiscard]] V colour() const { return ramps->colour.template lanes<V>(first, stride); }
	[[nodiscard]] V shape() const { return ramps->shape.template lanes<V>(first, stride); }
};

template <class V>
Lanes<V> ParamRamps::lanes(UintOf<V> phase, int32_t first) const {
	return {.phase = phase, .ramps = this, .first = first, .stride = 1};
}
inline Lanes<> ParamRamps::lanes_at(Argon<uint32_t> phase, int32_t k) const {
	return {.phase = phase, .ramps = this, .first = k, .stride = 0};
}

/// A point in a cycle where a core's wave isn't smooth, for the band limiting
/// An edge's size, read forwards: the value's jump, and the slope's change per cycle
struct EdgeSize {
	float jump;
	float slope_change;
};

struct Edge {
	enum class Kind : uint8_t {
		JUMP,   ///< The value jumps (a saw's drop): corrected with a polyBLEP
		CORNER, ///< The slope jumps (a triangle's peak): corrected with a polyBLAMP
	};
	uint32_t phase; ///< Where, UQ32. The wave's value at exactly this phase is the value after the edge
	Kind kind;
};

/// A core's edges in one cycle. Only where they are: the driver finds each edge's size by evaluating the core on
/// either side of it, so the band limiting always agrees with evaluate()
struct EdgeList {
	static constexpr size_t kMax = 4;
	std::array<Edge, kMax> edges; ///< Only the first `count` are set: not zeroed, as it's made every block
	size_t count = 0;

	constexpr void add(Edge edge) { edges[count++] = edge; }
	[[nodiscard]] constexpr const Edge* begin() const { return edges.data(); }
	[[nodiscard]] constexpr const Edge* end() const { return edges.data() + count; }
};

/// An oscillator core:
///  - `Coeffs`: what the core works out once per block from the block's params
///  - `coeffs(params)`: works that out
///  - `evaluate(coeffs, lanes)`: the wave at each of Lanes' samples. Branch-free NEON: no per-sample branches.
///    Written once for both widths, as a template on the float vector V:
///    `template <class V> static V evaluate(const Coeffs&, const Lanes<V>&)`, with V's constants written V{0.5f},
///    phases as UintOf<V>, and unit_phase() / signed_turns() for the phase as a float. The driver then renders it 8
///    samples at a time where it can (see Pair: about twice as fast on the A9). One that only takes Lanes<> (4) still
///    works, evaluated twice for 8, without the gain
///    It reads only the coeffs and the phase, so the wave (and its edges' sizes) are the same all block but for the
///    phase: the driver measures an edge once a block
///  - `edges(coeffs)`: where in a cycle the wave jumps or bends, at the block's params
///  - optionally `edge_size(coeffs, edge)`: one of those edges' size (EdgeSize), worked out from the coeffs, for the
///    driver to use rather than evaluating the core either side of it. Asked only for an edge a block crosses
template <class C>
concept OscillatorCore = requires(const typename C::Coeffs& coeffs, const Lanes<>& lanes, const BlockParams& params) {
	typename C::Coeffs;
	{ C::coeffs(params) } -> std::same_as<typename C::Coeffs>;
	{ C::evaluate(coeffs, lanes) } -> std::same_as<Argon<float>>;
	{ C::edges(coeffs) } -> std::same_as<EdgeList>;
};

/// Whether core @p C is written for 8 samples too (evaluate() takes Lanes<Vec8<float>>)
template <class C>
inline constexpr bool kEightWide =
    requires(const typename C::Coeffs& coeffs, const Lanes<Vec8<float>>& lanes) { C::evaluate(coeffs, lanes); };

/// Whether core @p C is smooth: it says so with `static constexpr bool kSmooth = true` (a sine). A smooth core has no
/// edges whatever its params, so the driver skips its band limiting altogether, at compile time, and can render it
/// with phase effects as cheaply as on a ramp
template <class C>
inline constexpr bool kSmoothCore = requires { requires C::kSmooth; };

/// A phase as a float in [0, 1), from UQ32, for a core's arithmetic. For either width
template <class U>
[[gnu::always_inline]] inline auto unit_phase(U phase) {
	return phase.template ConvertTo<float, 32>();
}

/// @p four as a vector as wide as @p V: itself, or in both halves
template <class V, class A>
[[gnu::always_inline]] inline V widen(A four) {
	if constexpr (std::is_same_v<V, A>) {
		return four;
	}
	else {
		return V{four, four};
	}
}

/// A phase as a float in [−½, ½): the same angle, read as signed (a cycle and a half's 0.75 is −0.25)
template <class U>
[[gnu::always_inline]] inline auto signed_turns(U phase) {
	return phase.template As<int32_t>().template ConvertTo<float, 32>();
}

/// @p value in every lane, broadcast right here rather than wherever the compiler likes. For loops short of
/// registers: GCC hoists any vector that doesn't change out of a loop, and where the loop needs more than NEON's 16
/// (the fused FM pass, part.cpp) it then spills them to the stack and reloads each with two loads every pass. This
/// keeps @p value in a core register (a float as its bits, so it's never moved over from a VFP register, which stalls
/// the A9) and makes it a vdup in the loop: one instruction, no vector register held
template <class T>
requires(sizeof(T) == 4)
[[gnu::always_inline]] inline Argon<T> splat_here(T value) {
#if defined(__arm__)
	uint32x4_t lanes;
	asm volatile("vdup.32 %q0, %1" : "=w"(lanes) : "r"(std::bit_cast<uint32_t>(value))); // volatile: stays here
	return Argon<uint32_t>{lanes}.As<T>();
#else // (a host build: the compiler's own choice)
	return Argon<T>{value};
#endif
}

/// The 4 floats at @p four (16-byte aligned), loaded right here, as splat_here(): one load in the loop, rather than a
/// vector register held all through it or a stack spill
[[gnu::always_inline]] inline Argon<float> load_here(const float* four) {
#if defined(__arm__)
	float32x4_t lanes;
	asm volatile("vld1.32 {%e0-%f0}, [%1:128]"
	             : "=w"(lanes)
	             : "r"(four), "m"(*reinterpret_cast<const float(*)[4]>(four)));
	return lanes;
#else
	return Argon<float>::Load(four);
#endif
}

/// A core's per-block constants, 4 to a row, for evaluate() to load where it uses them (load_row_here()) and take
/// as lanes (V{row.GetLane<n>()}, MultiplyAdd(x, row.GetLane<n>()), Multiply(row.GetLane<n>())): one register for
/// a moment per 4 of them, where each as its own vector would be held all through the render loop, which hasn't the
/// registers (the fused FM pass, part.cpp, spills them to the stack and reloads them every pass)
template <size_t kRows>
using ConstantRows = std::array<float, 4 * kRows>;

/// Row @p row of @p rows (ConstantRows), loaded right here, as load_here(): one load in the loop. Without
/// load_here()'s alignment hint, as the rows are in a Coeffs, which may be copied anywhere
template <class Rows>
[[gnu::always_inline]] inline Argon<float> load_row_here(const Rows& rows, size_t row) {
	const float* four = rows.data() + (4 * row);
#if defined(__arm__)
	float32x4_t lanes;
	asm volatile("vld1.32 {%e0-%f0}, [%1]" : "=w"(lanes) : "r"(four), "m"(*reinterpret_cast<const float(*)[4]>(four)));
	return lanes;
#else
	return Argon<float>::Load(four);
#endif
}

} // namespace deluge::dsp::fixed::analog
