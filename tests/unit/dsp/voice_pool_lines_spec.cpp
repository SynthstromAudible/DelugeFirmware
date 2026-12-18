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
// Slot-owned lines: a pool stage's per-part line follows the part's slot, not its lane, so it survives every re-lay,
// is the part's alone, starts silent in a reused slot, and a parked lane touches none.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"
#include "synth/pool/owned_pool.h"
#include "synth/pool/stage.h"
#include "synth/pool/voice_pool.h"

#include "pool_fake_chain.h"
#include "pool_harness.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <tuple>
#include <type_traits>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::synth::fp;
using deluge::dsp::f32;

namespace {

constexpr std::size_t kBlock = 32;

template <class T>
[[nodiscard]] auto echo_lane(const T& v, std::size_t l) {
	if constexpr (std::is_arithmetic_v<T>) {
		return v;
	}
	else {
		return v.get(l);
	}
}
template <class T, class S>
void put_echo_lane(T& v, std::size_t l, S x) {
	if constexpr (std::is_arithmetic_v<T>) {
		v = x;
	}
	else {
		v.set(l, x);
	}
}

/// A line stage: each sample writes gain · input into its part's line and outputs mix · input plus the sample written
/// kDelay samples before (0 until written: it counts what it has written, so a reused line starts silent).
struct EchoStage {
	static constexpr uint32_t kLength = 64;
	static constexpr uint32_t kDelay = 32;
	static constexpr std::size_t kLineBytes = kLength * sizeof(f32);

	struct Shared {
		bool operator==(const Shared&) const = default;
	};
	template <class V>
	struct CoefficientsT {
		V gain{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` as every pool type declares it.
		static constexpr auto fields = std::tuple{&CoefficientsT::gain};
	};
	template <class V>
	struct BlockT {
		V mix{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&BlockT::mix};
	};
	template <class V>
	struct StateT {
		deluge::dsp::fp::U32Of<V> line{}; ///< The slot plus one; 0 in a parked lane.
		deluge::dsp::fp::U32Of<V> write{};
		deluge::dsp::fp::U32Of<V> filled{};
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&StateT::line, &StateT::write, &StateT::filled};
	};
	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const NoteOn& on) { return {.gain = on.velocity}; }
	static StateT<f32> start(const Shared& /*shared*/, const NoteOn& on) { return {.line = on.slot + 1}; }
	template <class V>
	static void render_block(const Shared& /*shared*/, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io, const Lines& lines) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t l = 0; l < deluge::dsp::fp::kLanesOf<V>; ++l) {
			std::byte* at = lines.at(echo_lane(st.line, l));
			if (at == nullptr) {
				continue;
			}
			auto* line = reinterpret_cast<f32*>(at); // NOLINT(*-reinterpret-cast)
			uint32_t write = echo_lane(st.write, l);
			uint32_t filled = echo_lane(st.filled, l);
			const f32 gain = echo_lane(c.gain, l);
			const f32 mix = echo_lane(b.mix, l);
			for (V& y : io) {
				const f32 x = echo_lane(y, l);
				const f32 echo = filled >= kDelay ? line[(write - kDelay) % kLength] : 0.f;
				line[write % kLength] = x * gain;
				write = (write + 1) % kLength;
				filled = std::min(filled + 1, kLength);
				put_echo_lane(y, l, (x * mix) + echo);
			}
			put_echo_lane(st.write, l, write);
			put_echo_lane(st.filled, l, filled);
		}
	}
};

/// A line stage that makes its own input and recirculates it: each sample writes x · mix + echo / 2 into its line and
/// outputs it, the echo kDelay = 8 samples back (shorter than a block, so a block reads what it wrote), x a ramp of its
/// own. Its line depends on the block's mix, as a resonator's on its feedback.
struct LoopStage {
	static constexpr uint32_t kLength = 64;
	static constexpr uint32_t kDelay = 8;
	static constexpr std::size_t kLineBytes = kLength * sizeof(f32);
	using Shared = EchoStage::Shared;
	template <class V>
	using CoefficientsT = EchoStage::CoefficientsT<V>;
	template <class V>
	using BlockT = EchoStage::BlockT<V>;
	template <class V>
	using StateT = EchoStage::StateT<V>;
	static CoefficientsT<f32> coefficients(const Shared& shared, const NoteOn& on) {
		return EchoStage::coefficients(shared, on);
	}
	static StateT<f32> start(const Shared& shared, const NoteOn& on) { return EchoStage::start(shared, on); }
	template <class V>
	static void render_block(const Shared& /*shared*/, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io, const Lines& lines) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t l = 0; l < deluge::dsp::fp::kLanesOf<V>; ++l) {
			std::byte* at = lines.at(echo_lane(st.line, l));
			if (at == nullptr) {
				continue;
			}
			auto* line = reinterpret_cast<f32*>(at); // NOLINT(*-reinterpret-cast)
			uint32_t write = echo_lane(st.write, l);
			uint32_t filled = echo_lane(st.filled, l);
			const f32 gain = echo_lane(c.gain, l);
			const f32 mix = echo_lane(b.mix, l);
			for (V& y : io) {
				const f32 x = gain * (0.25f + (static_cast<f32>(write % 37) / 64.f));
				const f32 echo = filled >= kDelay ? line[(write + kLength - kDelay) % kLength] : 0.f;
				const f32 v = (x * mix) + (echo * 0.5f);
				line[write % kLength] = v;
				write = (write + 1) % kLength;
				filled = std::min(filled + 1, kLength);
				put_echo_lane(y, l, v);
			}
			put_echo_lane(st.write, l, write);
			put_echo_lane(st.filled, l, filled);
		}
	}
};

/// A ramp a part's own (its note and unison part), then its echo.
using Chain = std::tuple<pool_harness::BlockOnly<pool_fake::Ramp>, EchoStage>;
template <std::size_t kPolyphony>
using LinePool = OwnedPool<Chain, kPolyphony, kBlock>;
using Pool = LinePool<16>;
const Pool::Shared kShared{};
const Pool::Shared kFlipped{pool_fake::Ramp::Shared{.scale = -1.f}, EchoStage::Shared{}};

template <class Part, class Blocks>
void echo_controls(const Part& part, Blocks& blocks) {
	std::get<0>(blocks).step = 0.01f * (1.f + (static_cast<f32>(static_cast<int>(part.on.note) % 5)));
	std::get<1>(blocks).mix = 0.5f;
}

template <class P>
using Harness = pool_harness::Harness<P, kBlock>;

template <class P>
[[nodiscard]] std::unique_ptr<Harness<P>> harness() {
	auto h = std::make_unique<Harness<P>>(kShared, &echo_controls<typename P::Part, typename P::Blocks>);
	h->use_lines(EchoStage::kLineBytes);
	return h;
}

[[nodiscard]] std::size_t slot_of_voice(const auto& pool, auto voice) {
	std::size_t at = 999;
	pool.for_each_part([&](std::size_t slot, const auto& part) {
		if (part.voice == voice) {
			at = slot;
		}
	});
	return at;
}

} // namespace

// clang-format off
describe voice_pool_lines_spec_body("VoicePool lines", ${
	deluge::dsp::fp::FlushToZero ftz;

	it("keeps each part's line across lane moves", _ {
		auto h = harness<Pool>();
		uint32_t order = 0;
		std::vector<Pool::VoiceId> voices;
		for (std::size_t k = 0; k < 6; ++k) { // 1 → 6 parts: Mono, Poly2, Poly4, Poly4 + Poly2
			voices.push_back(h->pool.note_on({.note = 60.f + static_cast<f32>(k), .velocity = 0.5f + (0.05f * static_cast<f32>(k))}, ++order));
			h->block();
			h->block();
		}
		for (std::size_t k = 0; k < 5; ++k) { // and back to 1
			h->fade(voices[k]);
			for (int b = 0; b < 3; ++b) {
				h->block();
			}
		}
		expect(h->compared).to_be_greater_than(std::size_t{2000});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("gives each part its own slot's line, a parked lane touching none", _ {
		auto h = harness<Pool>();
		std::ignore = h->pool.note_on({.note = 60.f, .velocity = 0.9f}, 1);
		std::ignore = h->pool.note_on({.note = 64.f, .velocity = 0.2f}, 2);
		std::ignore = h->pool.note_on({.note = 67.f, .velocity = 0.6f}, 3); // three parts: a Poly4 bank, lane 3 parked
		for (int b = 0; b < 8; ++b) {
			h->block();
		}
		expect(h->compared).to_equal(std::size_t{3 * 8 * kBlock});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("hears nothing of a slot's previous part", _ {
		auto h = harness<Pool>();
		const auto first = h->pool.note_on({.note = 60.f, .velocity = 1.f}, 1);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		const std::size_t slot = slot_of_voice(h->pool, first);
		h->fade(first);
		for (int b = 0; b < 3; ++b) {
			h->block();
		}
		expect(h->pool.live_parts()).to_equal(std::size_t{0});
		const auto second = h->pool.note_on({.note = 62.f, .velocity = 0.4f}, 2);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		expect(slot_of_voice(h->pool, second)).to_equal(slot); // the same slot, its line written by the first
		expect(h->mismatches).to_equal(std::size_t{0});        // and silent of it: its Solo's line is fresh
	});

	it("runs a late note over its own line", _ {
		auto h = harness<Pool>();
		std::ignore = h->pool.note_on({.note = 60.f}, 1);
		h->block();
		std::ignore = h->pool.note_on({.note = 63.f, .velocity = 0.7f, .offset = 17}, 2);
		for (int b = 0; b < 6; ++b) {
			h->block();
		}
		expect(h->compared).to_be_greater_than(std::size_t{6 * kBlock});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("keeps a fading part's line while the note that stole it starts", _ {
		auto h = harness<LinePool<1>>();
		std::ignore = h->pool.note_on({.note = 60.f, .velocity = 0.8f}, 1);
		for (int b = 0; b < 3; ++b) {
			h->block();
		}
		std::ignore = h->pool.note_on({.note = 65.f, .velocity = 0.5f}, 2);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("crosses a held part over an edit to a later stage's Shared while its line stage's controls change", _ {
		using LoopChain = std::tuple<LoopStage, pool_harness::BlockOnly<pool_fake::Gate>>;
		using LoopPool = OwnedPool<LoopChain, 16, kBlock>;
		static uint32_t block = 0; // the controls move every block: the mix the line is written with
		const auto controls = [](const LoopPool::Part& /*part*/, LoopPool::Blocks& b) {
			std::get<0>(b).mix = 0.3f + (0.1f * static_cast<f32>(block % 5));
			std::get<1>(b).gain = 1.f;
		};
		const LoopPool::Shared shared{};
		const LoopPool::Shared edited{LoopStage::Shared{}, pool_fake::Gate::Shared{.release_samples = 90.f}};
		auto pool = std::make_unique<LoopPool>();
		std::vector<std::byte> lines(pool->capacity() * LoopStage::kLineBytes);
		pool->set_lines({.base = lines.data(), .stride = LoopStage::kLineBytes});
		pool->set_shared(shared);
		const NoteOn on{.note = 60.f, .velocity = 0.8f};
		std::ignore = pool->note_on(on, 1);
		pool_harness::Solo<LoopChain, kBlock> solo{shared, {}, on, LoopStage::kLineBytes};
		LoopPool::Blocks blocks{};
		block = 0;
		for (; block < 3; ++block) {
			pool->render(kBlock, +controls);
			controls(LoopPool::Part{.on = on}, blocks);
			std::ignore = solo.block(blocks);
		}
		pool->set_shared(edited);
		pool->render(kBlock, +controls);
		controls(LoopPool::Part{.on = on}, blocks);
		auto old = solo.crossing_out(static_cast<f32>(kBlock));
		auto fresh = solo.crossed(edited, {}, on, static_cast<f32>(kBlock));
		const auto a = old.block(blocks);
		const auto b = fresh.block(blocks);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < kBlock; ++i) {
			differ += pool->output(0, i) != b[i] + a[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		++block;
		pool->render(kBlock, +controls);
		controls(LoopPool::Part{.on = on}, blocks);
		const auto c = fresh.block(blocks);
		differ = 0;
		for (std::size_t i = 0; i < kBlock; ++i) {
			differ += pool->output(0, i) != c[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(voice_pool_lines_spec, voice_pool_lines_spec_body)
