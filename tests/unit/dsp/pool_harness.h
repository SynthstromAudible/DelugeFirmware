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

// The voice pool specs' reference: Solo renders one part alone through a chain's stages over f32, as a Mono bank
// does; Harness runs a pool beside a Solo per part and counts where they differ, and by how much.

#include "dsp/core/sample.h"
#include "synth/pool/stage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace pool_harness {

using deluge::dsp::f32;
using deluge::synth::fp::NoteOn;

template <class Chain, std::size_t kBlock>
class Solo;

/// One part through @p Stages alone, over f32: each stage's coefficients and start state for its note, its block
/// values as the caller gives them, and the stages' hooks as the pool calls them.
template <class... Stages, std::size_t kBlock>
class Solo<std::tuple<Stages...>, kBlock> {
public:
	using Shared = std::tuple<typename Stages::Shared...>;
	using Blocks = std::tuple<typename Stages::template BlockT<f32>...>;

	Solo(const Shared& shared, const NoteOn& on) : shared_{shared} {
		each([&]<std::size_t I, class S>() {
			std::get<I>(coefficients_) = S::coefficients(std::get<I>(shared_), on);
			std::get<I>(state_) = S::start(std::get<I>(shared_), on);
		});
	}

	/// Every stage's release hook.
	void release() {
		each([&]<std::size_t I, class S>() {
			if constexpr (deluge::synth::fp::has_release<S>) {
				S::release(std::get<I>(shared_), std::get<I>(coefficients_), std::get<I>(state_));
			}
		});
	}
	/// Every stage's fade hook.
	void fade() {
		each([&]<std::size_t I, class S>() {
			if constexpr (deluge::synth::fp::has_fade<S>) {
				S::fade(std::get<I>(shared_), std::get<I>(state_));
			}
		});
	}
	/// One block, stage by stage, with @p blocks as the block values.
	[[nodiscard]] std::array<f32, kBlock> block(const Blocks& blocks) {
		std::array<f32, kBlock> io{};
		each([&]<std::size_t I, class S>() {
			S::render_block(std::get<I>(shared_), std::get<I>(coefficients_), std::get<I>(blocks), std::get<I>(state_),
			                std::span<f32>{io});
		});
		return io;
	}

private:
	template <class F>
	static void each(const F& f) {
		[&]<std::size_t... I>(std::index_sequence<I...>) {
			(f.template operator()<I, Stages>(), ...);
		}(std::index_sequence_for<Stages...>{});
	}

	Shared shared_;
	std::tuple<typename Stages::template CoefficientsT<f32>...> coefficients_{};
	std::tuple<typename Stages::template StateT<f32>...> state_{};
};

/// A pool and a Solo per part side by side: each block, every live part's output against its Solo's. A Solo starts at
/// the block its part is first live, as the pool admits it; release() releases the live parts' Solos.
template <class Pool, std::size_t kBlock>
struct Harness {
	using Part = Pool::Part;
	using Controls = void (*)(const Part&, typename Pool::Blocks&);
	using Key = std::pair<typename Pool::VoiceId, uint32_t>;

	Harness(const typename Pool::Shared& s, Controls c) : shared{s}, controls{c} { pool.set_shared(shared); }

	Pool pool;
	typename Pool::Shared shared;
	Controls controls;
	std::map<Key, Solo<typename Pool::Chain, kBlock>> solos;
	std::set<Key> faded;
	std::size_t mismatches = 0; ///< Samples whose bits differ from the Solo's.
	std::size_t compared = 0;   ///< Samples compared.
	f32 worst = 0.f;            ///< The largest |pool − solo|.
	f32 peak = 0.f;             ///< The largest |solo|, the scale of a gain error.

	void release(typename Pool::VoiceId voice) {
		pool.release(voice);
		for (auto& [key, solo] : solos) {
			if (key.first == voice) {
				solo.release();
			}
		}
	}
	/// Fades the Solos of the parts the pool marked leaving since the last block.
	void follow_steals() {
		pool.for_each_part([&](std::size_t /*slot*/, const Part& part) {
			if (part.leaving && !part.faded) {
				auto entry = solos.find({part.voice, part.on.unison_part});
				if (entry != solos.end() && faded.insert(entry->first).second) {
					entry->second.fade();
				}
			}
		});
	}
	void block() {
		follow_steals();
		pool.render(kBlock, controls);
		pool.for_each_part([&](std::size_t slot, const Part& part) {
			auto entry = solos.try_emplace(Key{part.voice, part.on.unison_part}, shared, part.on).first;
			typename Pool::Blocks blocks{};
			controls(part, blocks);
			const std::array<f32, kBlock> want = entry->second.block(blocks);
			for (std::size_t i = 0; i < kBlock; ++i) {
				const f32 got = pool.output(slot, i);
				++compared;
				if (got != want[i]) {
					++mismatches;
				}
				worst = std::max(worst, std::fabs(got - want[i]));
				peak = std::max(peak, std::fabs(want[i]));
			}
		});
	}
};

} // namespace pool_harness
