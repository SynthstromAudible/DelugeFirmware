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

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/types.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/physical/modal_bank.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief fp::ModalResonator: one 64-mode resonator as four lanes of ModalBank<16>, its block rendered modes outer and
/// the block inner, so a group of four modes keeps its state in registers for the whole block.
namespace deluge::dsp::fp {

/// @brief How a new configure reaches the modes' filter terms.
enum class TermChange : uint8_t {
	JUMP,  ///< At the next block's first sample (Bank<ModalBank<16>, 4>'s behaviour).
	GLIDE, ///< Linearly across the next block, landing at its last sample.
};

/// @brief One 64-mode resonator: four lanes of ModalBank<16> (mode i in lane i mod 4, voicing::deinterleave_modes).
/// @details A block prepares the four lanes as ModalBank does (its gains ramping, modes at rest taking their targets),
/// then renders one group of four modes at a time over the whole block, each sample's four lane sums accumulated in
/// mode order and added in lane order at the end: at fixed settings, and on a JUMP change, the output is
/// Bank<ModalBank<16>, 4, mix::Sum>'s bit for bit. On a GLIDE change each mode's SVF terms (a1, a2, a3) step linearly
/// from the last block's to this one's across the block, landing on them at its last sample; a mode at rest (one that
/// was out of use, and every mode after reset(), is) takes its terms at once. Blocks of up to kMaxBlock samples.
class ModalResonator {
	using K = ModalBank<16>;
	using V = Pack<f32, 4>;

public:
	static constexpr std::size_t kModes = 64;
	static constexpr std::size_t kMaxBlock = 128;

	/// @brief Takes @p lanes' settings for the next block, the terms reaching it as @p change says.
	void configure(const std::array<K::Settings, 4>& lanes, TermChange change) {
		for (std::size_t l = 0; l < 4; ++l) {
			const K::Coefficients c = K::coefficients(lanes[l]);
			for (std::size_t i = 0; i < 16; ++i) {
				c_.frequency[i].set(l, c.frequency[i]);
				c_.q[i].set(l, c.q[i]);
				c_.target_left[i].set(l, c.target_left[i]);
				c_.target_right[i].set(l, c.target_right[i]);
			}
			c_.active.set(l, c.active);
		}
		change_ = change;
	}

	/// @brief Silence: every mode at rest, and the next block takes its terms at once.
	void reset() {
		s_ = {};
		prev_ = {};
		have_prev_ = false;
	}

	/// @brief One block of @p in (at most kMaxBlock samples) into @p left and @p right, the same length.
	void render_block(Signal in, Buffer left, Buffer right) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::size_t n = in.size();
		assert(n <= kMaxBlock && left.size() == n && right.size() == n);
		K::prepare_into(c_, s_, n, b_);
		std::fill_n(acc_left_.begin(), n, V{0.f});
		std::fill_n(acc_right_.begin(), n, V{0.f});
		const bool glide = change_ == TermChange::GLIDE && have_prev_;
		for (std::size_t i = 0; i < b_.bound; ++i) {
			glide ? group<true>(i, in) : group<false>(i, in);
		}
		for (std::size_t t = 0; t < n; ++t) {
			left[t] = ((acc_left_[t].get(0) + acc_left_[t].get(1)) + acc_left_[t].get(2)) + acc_left_[t].get(3);
			right[t] = ((acc_right_[t].get(0) + acc_right_[t].get(1)) + acc_right_[t].get(2)) + acc_right_[t].get(3);
		}
		// The terms this block landed on, exactly: what a glide next block starts from (0 for a mode out of use)
		for (std::size_t i = 0; i < 16; ++i) {
			const bool used = i < b_.bound;
			prev_.a1[i] = used ? b_.a1[i] : V{0.f};
			prev_.a2[i] = used ? b_.a2[i] : V{0.f};
			prev_.a3[i] = used ? b_.a3[i] : V{0.f};
		}
		have_prev_ = true;
		change_ = TermChange::JUMP; // a block without a configure keeps its terms
	}

private:
	struct Terms {
		std::array<V, 16> a1{};
		std::array<V, 16> a2{};
		std::array<V, 16> a3{};
	};

	/// Mode group @p i (mode i of each lane) over the block; with @p Glide its terms ramp from the last block's.
	template <bool Glide>
	[[gnu::always_inline]] void group(std::size_t i, Signal in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::select;
		const std::size_t n = in.size();
		V a1 = b_.a1[i];
		V a2 = b_.a2[i];
		V a3 = b_.a3[i];
		V d1{0.f};
		V d2{0.f};
		V d3{0.f};
		V ic1 = s_.ic1[i];
		V ic2 = s_.ic2[i];
		if constexpr (Glide) {
			// A lane at rest takes its terms at once (a mode that was out of use is at rest: prepare zeroed it)
			const V zero{0.f};
			const V one{1.f};
			const auto at_rest = select(abs(ic1) <= zero, abs(ic2), one) <= zero;
			const V from1 = select(at_rest, a1, prev_.a1[i]);
			const V from2 = select(at_rest, a2, prev_.a2[i]);
			const V from3 = select(at_rest, a3, prev_.a3[i]);
			const V inv{1.f / static_cast<f32>(n)};
			d1 = (a1 - from1) * inv;
			d2 = (a2 - from2) * inv;
			d3 = (a3 - from3) * inv;
			a1 = from1; // a1..a3 now hold where the ramp starts
			a2 = from2;
			a3 = from3;
		}
		const V start1 = a1;
		const V start2 = a2;
		const V start3 = a3;
		const V sl = b_.step_left[i];
		const V sr = b_.step_right[i];
		V gl = s_.gain_left[i];
		V gr = s_.gain_right[i];
		for (std::size_t t = 0; t < n; ++t) {
			if constexpr (Glide) {
				// Each sample's terms from the start, not by repeated steps: no drift, and the last sample lands
				const V k{static_cast<f32>(t + 1)};
				a1 = mul_add(start1, d1, k);
				a2 = mul_add(start2, d2, k);
				a3 = mul_add(start3, d3, k);
			}
			V v2{};
			const V bp = svf_tick(a1, a2, a3, ic1, ic2, V{in[t]}, v2);
			gl = gl + sl;
			gr = gr + sr;
			acc_left_[t] = mul_add(acc_left_[t], gl, bp);
			acc_right_[t] = mul_add(acc_right_[t], gr, bp);
		}
		s_.ic1[i] = ic1;
		s_.ic2[i] = ic2;
		s_.gain_left[i] = gl;
		s_.gain_right[i] = gr;
	}

	K::CoefficientsT<V> c_{};
	K::StateT<V> s_{};
	K::BlockT<V> b_{};
	Terms prev_{};
	bool have_prev_ = false;
	TermChange change_ = TermChange::JUMP;
	alignas(16) std::array<V, kMaxBlock> acc_left_{};
	alignas(16) std::array<V, kMaxBlock> acc_right_{};
};

} // namespace deluge::dsp::fp
