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

// The voice pool spec's fake chain: a ramp generator and a velocity gate with a counted release, each written once
// over V so a lane's result is the scalar's bit for bit.

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"
#include "synth/pool/stage.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <type_traits>

namespace pool_fake {

using deluge::dsp::f32;
using deluge::synth::fp::NoStep;
using deluge::synth::fp::NoteOn;

/// A generator: value += step each sample; out = (value + offset) · scale; ticks counts samples (a u32 field).
struct Ramp {
	struct Shared {
		f32 scale = 1.f;
	};
	template <class V>
	struct CoefficientsT {
		V offset{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::offset};
	};
	template <class V>
	struct BlockT {
		V step{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&BlockT::step};
	};
	template <class V>
	struct StateT {
		V value{};
		deluge::dsp::fp::U32Of<V> ticks{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&StateT::value, &StateT::ticks};
	};
	template <class V>
	using StepT = NoStep;
	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const NoteOn& on) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return {.offset = (on.note * 0.01f) + (static_cast<f32>(on.unison_part) * 0.1f)};
	}
	static StateT<f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	template <class V>
	static NoStep begin(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, const BlockT<V>& /*b*/,
	                    const StateT<V>& /*st*/, std::size_t /*n*/) {
		return {};
	}
	template <class V>
	static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, const StateT<V>& /*st*/,
	                              std::size_t n) {
		return n;
	}
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, StateT<V>& /*st*/,
	                        std::size_t /*m*/) {}
	struct Stepper {
		f32 scale;
		template <class V>
		[[nodiscard]] V step(const CoefficientsT<V>& c, const BlockT<V>& b, const NoStep& /*prepared*/, StateT<V>& st,
		                     V /*x*/) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			st.value = st.value + b.step;
			st.ticks = st.ticks + deluge::dsp::fp::U32Of<V>{uint32_t{1}};
			return (st.value + c.offset) * V{scale};
		}
	};
	template <class F>
	static void with_stepper(const Shared& shared, const F& f) {
		f(Stepper{shared.scale});
	}
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
		const Stepper stepper{shared.scale};
		for (V& y : io) {
			y = stepper.step<V>(c, b, NoStep{}, st, y);
		}
	}
};

/// A gate: out = in · level · gain while remaining > 0; a held part's remaining is huge, a release sets it to the
/// release length, a fade to the fade length; remaining falls by one each sample.
struct Gate {
	struct Shared {
		f32 release_samples = 40.f;
		f32 fade_samples = 8.f;
	};
	static constexpr f32 kHeld = 1e30f;
	template <class V>
	struct CoefficientsT {
		V level{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&CoefficientsT::level};
	};
	template <class V>
	struct BlockT {
		V gain{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&BlockT::gain};
	};
	template <class V>
	struct StateT {
		V remaining{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&StateT::remaining};
	};
	template <class V>
	using StepT = NoStep;
	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const NoteOn& on) {
		return {.level = on.velocity};
	}
	static StateT<f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {.remaining = kHeld}; }
	template <class V>
	static NoStep begin(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, const BlockT<V>& /*b*/,
	                    const StateT<V>& /*st*/, std::size_t /*n*/) {
		return {};
	}
	template <class V>
	static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, const StateT<V>& /*st*/,
	                              std::size_t n) {
		return n;
	}
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, StateT<V>& /*st*/,
	                        std::size_t /*m*/) {}
	struct Stepper {
		template <class V>
		[[nodiscard]] static V step(const CoefficientsT<V>& c, const BlockT<V>& b, const NoStep& /*prepared*/,
		                            StateT<V>& st, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			using deluge::dsp::select; // the scalar form; a Pack's is its hidden friend
			const V y = select(st.remaining > V{0.f}, (x * c.level) * b.gain, V{0.f});
			st.remaining = st.remaining - V{1.f};
			return y;
		}
	};
	template <class F>
	static void with_stepper(const Shared& /*shared*/, const F& f) {
		f(Stepper{});
	}
	template <class V>
	static void render_block(const Shared& /*shared*/, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
		for (V& y : io) {
			y = Stepper::step<V>(c, b, NoStep{}, st, y);
		}
	}
	static void release(const Shared& shared, const CoefficientsT<f32>& /*c*/, StateT<f32>& st) {
		st.remaining = std::min(st.remaining, shared.release_samples);
	}
	static void fade(const Shared& shared, StateT<f32>& st) {
		st.remaining = std::min(st.remaining, shared.fade_samples);
	}
	static bool finished(const StateT<f32>& st) { return st.remaining <= 0.f; }
};

/// The lanes of @p v, as an array of scalars (one for a scalar).
template <class V>
std::array<f32, sizeof(V) / sizeof(f32)> lanes_of(const V& v) {
	std::array<f32, sizeof(V) / sizeof(f32)> out{};
	if constexpr (std::is_same_v<V, f32>) {
		out[0] = v;
	}
	else {
		for (std::size_t k = 0; k < out.size(); ++k) {
			out[k] = v.get(k);
		}
	}
	return out;
}

/// A per-lane event: each lane is closed (passes 0) until its wait runs out, then open (passes its input). Whether a
/// lane is open is fixed for a run by prepare_run, and a run ends where any lane's wait does, so a loop that ignored
/// the runs would keep a lane closed too long. The wait is the note mod 7, in samples.
struct Countdown {
	struct Shared {};
	template <class V>
	struct CoefficientsT {
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple<>{};
	};
	template <class V>
	struct BlockT {
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple<>{};
	};
	template <class V>
	struct StateT {
		V wait{};
		V open{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&StateT::wait, &StateT::open};
	};
	template <class V>
	using StepT = NoStep;
	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	static StateT<f32> start(const Shared& /*shared*/, const NoteOn& on) {
		return {.wait = static_cast<f32>(static_cast<int>(on.note) % 7)};
	}
	template <class V>
	static NoStep begin(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, const BlockT<V>& /*b*/,
	                    const StateT<V>& /*st*/, std::size_t /*n*/) {
		return {};
	}
	/// The samples until the first lane still waiting opens; n when none waits.
	template <class V>
	static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, const StateT<V>& st,
	                              std::size_t n) {
		std::size_t m = n;
		for (const f32 w : lanes_of(st.wait)) {
			if (w > 0.f) {
				m = std::min(m, static_cast<std::size_t>(w));
			}
		}
		return m;
	}
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& /*c*/, StateT<V>& st, std::size_t /*m*/) {
		using deluge::dsp::select;
		st.open = select(st.wait > V{0.f}, V{0.f}, V{1.f});
	}
	struct Stepper {
		template <class V>
		[[nodiscard]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& /*b*/, const NoStep& /*prepared*/,
		                            StateT<V>& st, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			using deluge::dsp::max;
			st.wait = max(st.wait - V{1.f}, V{0.f});
			return x * st.open;
		}
	};
	template <class F>
	static void with_stepper(const Shared& /*shared*/, const F& f) {
		f(Stepper{});
	}
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
		const std::size_t n = io.size();
		std::size_t i = 0;
		while (i < n) {
			const std::size_t m = run_length(shared, c, st, n - i);
			prepare_run(shared, c, st, m);
			for (const std::size_t end = i + m; i < end; ++i) {
				io[i] = Stepper::step<V>(c, b, NoStep{}, st, io[i]);
			}
		}
	}
};

/// @p S without its step form: the same stage rendered only a whole block at a time, the fused render's reference.
template <class S>
struct BlockOnly {
	using Shared = S::Shared;
	template <class V>
	using CoefficientsT = S::template CoefficientsT<V>;
	template <class V>
	using BlockT = S::template BlockT<V>;
	template <class V>
	using StateT = S::template StateT<V>;
	static CoefficientsT<f32> coefficients(const Shared& shared, const NoteOn& on) {
		return S::coefficients(shared, on);
	}
	static StateT<f32> start(const Shared& shared, const NoteOn& on) { return S::start(shared, on); }
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
		S::render_block(shared, c, b, st, io);
	}
	static void release(const Shared& shared, const CoefficientsT<f32>& c, StateT<f32>& st)
	requires deluge::synth::fp::has_release<S>
	{
		S::release(shared, c, st);
	}
	static void fade(const Shared& shared, StateT<f32>& st)
	requires deluge::synth::fp::has_fade<S>
	{
		S::fade(shared, st);
	}
	static bool finished(const StateT<f32>& st)
	requires deluge::synth::fp::has_finished<S>
	{
		return S::finished(st);
	}
};

using Chain = std::tuple<Ramp, Gate>;

} // namespace pool_fake
