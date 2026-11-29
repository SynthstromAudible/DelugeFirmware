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
#include <cstdint>
#include <span>
#include <tuple>

namespace pool_fake {

using deluge::dsp::f32;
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
	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const NoteOn& on) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return {.offset = (on.note * 0.01f) + (static_cast<f32>(on.unison_part) * 0.1f)};
	}
	static StateT<f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (V& y : io) {
			st.value = st.value + b.step;
			st.ticks = st.ticks + deluge::dsp::fp::U32Of<V>{uint32_t{1}};
			y = (st.value + c.offset) * V{shared.scale};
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
	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const NoteOn& on) {
		return {.level = on.velocity};
	}
	static StateT<f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {.remaining = kHeld}; }
	template <class V>
	static void render_block(const Shared& /*shared*/, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using deluge::dsp::select; // the scalar form; a Pack's is its hidden friend
		for (V& y : io) {
			y = select(st.remaining > V{0.f}, (y * c.level) * b.gain, V{0.f});
			st.remaining = st.remaining - V{1.f};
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

using Chain = std::tuple<Ramp, Gate>;

} // namespace pool_fake
