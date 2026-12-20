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

// fp::VoicePool against a fake two-stage chain: the stage contract, placement, the packing invariant, release,
// retire, steals, culls and cost.

#include "dsp/core/pack.h"
#include "dsp/core/types.h"
#include "dsp/float/flush_to_zero.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/owned_pool.h"
#include "synth/pool/stage.h"
#include "synth/pool/voice_pool.h"

#include "pool_fake_chain.h"
#include "pool_harness.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::synth::fp;

static_assert(pool_stage<pool_fake::Ramp>);
static_assert(pool_stage<pool_fake::Gate>);
static_assert(!has_finished<pool_fake::Ramp>);
static_assert(has_release<pool_fake::Gate> && has_finished<pool_fake::Gate>);

namespace {

using Pool = OwnedPool<pool_fake::Chain, 16, 32>;
using deluge::dsp::f32;
constexpr std::size_t kBlock = 32;

/// The controls every part gets: its step from its note, its gain from its unison part.
void fake_controls(const Pool::Part& part, Pool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks).step = part.on.note * 0.001f;
	std::get<1>(blocks).gain = 1.f + (static_cast<f32>(part.on.unison_part) * 0.25f);
}

/// The fake chain's sound.
const Pool::Shared kShared{pool_fake::Ramp::Shared{.scale = 0.5f}, pool_fake::Gate::Shared{.release_samples = 40.f}};

/// An owner's state of a part for the lanes-are-parts specs: the voice of the part it was last given, and its blocks.
template <class V>
struct Tag {
	V owner{};
	V blocks{};
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&Tag::owner, &Tag::blocks};
};
using TaggedPool = OwnedPool<pool_fake::Chain, 16, 32, Tag>;
using TaggedVoices = VoicePool<pool_fake::Chain, 32, Tag>;

[[nodiscard]] f32 lane_value(f32 v, std::size_t /*k*/) {
	return v;
}
template <std::size_t N>
[[nodiscard]] f32 lane_value(const deluge::dsp::Pack<f32, N>& v, std::size_t k) {
	return v.get(k);
}
void set_lane_value(f32& v, std::size_t /*k*/, f32 x) {
	v = x;
}
template <std::size_t N>
void set_lane_value(deluge::dsp::Pack<f32, N>& v, std::size_t k, f32 x) {
	v.set(k, x);
}

/// The lanes-are-parts script: notes on, fades and an offset note across 40 blocks, through Mono, Poly4, Poly2 and
/// Poly4 + Mono banks and a part running ahead. Each block @p each runs it, then @p render renders it.
template <class Pool, class Render>
void relay_script(Pool& pool, const Render& render) {
	std::array<uint32_t, 8> v{};
	for (std::size_t b = 0; b < 40; ++b) {
		switch (b) {
		case 0:
			v[0] = pool.note_on({.note = 60.f}, 1);
			break;
		case 5:
			for (std::size_t k = 1; k < 4; ++k) {
				v[k] = pool.note_on({.note = 60.f + static_cast<f32>(k)}, static_cast<uint32_t>(k + 1));
			}
			break;
		case 10:
			pool.fade(v[1]);
			pool.fade(v[2]);
			break;
		case 15:
			for (std::size_t k = 4; k < 7; ++k) {
				v[k] = pool.note_on({.note = 60.f + static_cast<f32>(k)}, static_cast<uint32_t>(k + 1));
			}
			break;
		case 20:
			v[7] = pool.note_on({.note = 70.f, .offset = 17}, 9);
			break;
		case 25:
			for (std::size_t k = 0; k < 7; ++k) {
				if (k != 5) {
					pool.fade(v[k]);
				}
			}
			break;
		default:
			break;
		}
		render(b);
	}
}

/// The shared harness on the fake chain.
struct Harness : pool_harness::Harness<Pool, kBlock> {
	Harness() : pool_harness::Harness<Pool, kBlock>{kShared, fake_controls} {}
};

/// A pool over heap storage of a given polyphony.
struct HeapPool {
	using Pool = VoicePool<pool_fake::Chain, kBlock>;
	explicit HeapPool(std::size_t polyphony)
	    : bytes(Pool::storage_bytes(polyphony) + Pool::kStorageAlign), pool{aligned(bytes), polyphony} {}
	static std::span<std::byte> aligned(std::vector<std::byte>& b) {
		void* p = b.data();
		std::size_t space = b.size();
		std::align(Pool::kStorageAlign, b.size() - Pool::kStorageAlign, p, space);
		return {static_cast<std::byte*>(p), b.size() - Pool::kStorageAlign};
	}
	std::vector<std::byte> bytes;
	Pool pool;
};

/// Pools of the fake stages, fused and stage by stage (BlockOnly hides the step form).
template <class... S>
using FakePool = OwnedPool<std::tuple<S...>, 16, kBlock>;
using pool_fake::Countdown;
using pool_fake::Gate;
using pool_fake::Ramp;
using pool_harness::BlockOnly;

/// Controls for any fake chain that starts with a Ramp (and may end with a Gate): as fake_controls.
template <class Part, class Blocks>
void any_controls(const Part& part, Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks).step = part.on.note * 0.001f;
	if constexpr (requires { std::get<std::tuple_size_v<Blocks> - 1>(blocks).gain; }) {
		std::get<std::tuple_size_v<Blocks> - 1>(blocks).gain = 1.f + (static_cast<f32>(part.on.unison_part) * 0.25f);
	}
}

/// Any fake chain's controls, for a Twin.
constexpr auto kAnyControls = [](const auto& part, auto& blocks) { any_controls(part, blocks); };

/// A Twin of @p A (fused) and @p B (stage by stage) fed one script in blocks of @p n: notes every other block, a
/// two-part unison voice, a release, then more notes than the pool holds (steals).
template <class A, class B>
auto fused_against(const typename A::Shared& shared, std::size_t n, std::size_t blocks = 14) {
	pool_harness::Twin<A, B, kBlock, decltype(kAnyControls)> h{shared, kAnyControls, n};
	uint32_t order = 0;
	uint32_t first = 0;
	for (std::size_t k = 0; k < blocks; ++k) {
		if (k % 2 == 0 && k < 10) {
			const uint32_t v = h.pool.note_on({.note = 60.f + static_cast<f32>(k), .velocity = 0.8f}, ++order);
			first = first == 0 ? v : first;
		}
		if (k == 3) {
			std::ignore = h.pool.note_on({.note = 70.f, .velocity = 0.6f, .unison_count = 2}, ++order);
		}
		if (k == 6) {
			h.release(first);
		}
		if (k == 8) {
			for (int extra = 0; extra < 14; ++extra) {
				std::ignore = h.pool.note_on({.note = 40.f + static_cast<f32>(extra), .velocity = 0.5f}, ++order);
			}
		}
		h.block();
	}
	return h;
}

/// A note @p on's first block through render_into (gain 1 left), against its Solo started at its offset with @p hooks
/// applied (at their own samples): the samples that differ.
template <class Hooks>
std::size_t first_block_differs(const NoteOn& on, const Hooks& hooks) {
	auto pool = std::make_unique<Pool>();
	pool->set_shared(kShared);
	const auto voice = pool->note_on(on, 1);
	pool_harness::Solo<pool_fake::Chain, kBlock> solo{kShared, on};
	hooks(*pool, voice, solo);
	std::vector<f32> left(kBlock, 0.f);
	std::vector<f32> right(kBlock, 0.f);
	pool->render_into(
	    kBlock, fake_controls, [](const Pool::Part&) { return StereoGain{.left = 1.f, .right = 0.f}; }, left, right);
	Pool::Blocks blocks{};
	fake_controls(Pool::Part{.on = on}, blocks);
	const auto want = solo.block(blocks, kBlock - on.offset);
	std::size_t differ = 0;
	for (std::size_t i = 0; i < kBlock; ++i) {
		differ += left[i] != (i < on.offset ? 0.f : want[i - on.offset]) ? 1 : 0;
	}
	return differ;
}

const std::tuple<Ramp::Shared, Gate::Shared> kFakeShared{Ramp::Shared{.scale = 0.5f},
                                                         Gate::Shared{.release_samples = 40.f}};
/// kShared with the Ramp's code path changed: its slope flipped.
const Pool::Shared kFlipped{Ramp::Shared{.scale = -0.25f}, Gate::Shared{.release_samples = 40.f}};
using Solo = pool_harness::Solo<pool_fake::Chain, kBlock>;
const std::tuple<Ramp::Shared, Countdown::Shared, Gate::Shared> kCountdownShared{
    Ramp::Shared{.scale = 0.5f}, Countdown::Shared{}, Gate::Shared{.release_samples = 40.f}};

/// What render_into gave for @p parts parts, against references from the same notes rendered to buffers.
struct Mixed {
	std::vector<f32> left;
	std::size_t bank_order_differs = 0; ///< Samples unequal to the bank-order sum of the buffers.
	f32 worst_against_slot_order = 0.f; ///< The largest |mix − slot-order sum| over the sum of |terms|.
	std::size_t parked_lanes = 0;       ///< Lanes of live banks holding no part.
};

/// @p parts notes into pool A through render_into and into a twin pool B through render; B's blocks summed as
/// render_into promises (pool_harness::bank_order_mix), and slot by slot.
template <class P = Pool>
Mixed mixed(std::size_t parts, const typename P::Shared& shared = kShared) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	auto a = std::make_unique<P>();
	auto b = std::make_unique<P>();
	a->set_shared(shared);
	b->set_shared(shared);
	for (std::size_t p = 0; p < parts; ++p) {
		const NoteOn on{.note = 50.f + static_cast<f32>(p), .velocity = 0.9f - (0.05f * static_cast<f32>(p))};
		std::ignore = a->note_on(on, static_cast<uint32_t>(p + 1));
		std::ignore = b->note_on(on, static_cast<uint32_t>(p + 1));
	}
	Mixed m;
	m.left.assign(kBlock, 0.f);
	std::vector<f32> right(kBlock, 0.f);
	a->render_into(
	    kBlock, kAnyControls, [](const auto& part) { return pool_harness::test_gain(part.on); }, m.left, right);
	b->render(kBlock, kAnyControls);
	std::vector<f32> want_l(kBlock, 0.f);
	std::vector<f32> want_r(kBlock, 0.f);
	pool_harness::bank_order_mix(*b, kBlock, want_l, want_r);
	const Shapes shapes = b->shapes();
	const std::size_t remainder_lanes =
	    shapes.remainder == Width::Poly2 ? 2 : (shapes.remainder == Width::Mono ? 1 : 0);
	m.parked_lanes = (4 * shapes.poly4_banks()) + remainder_lanes - b->live_parts();
	for (std::size_t i = 0; i < kBlock; ++i) {
		f32 slot_l = 0.f;
		f32 scale = 0.f;
		b->for_each_part([&](std::size_t slot, const typename P::Part& part) {
			const f32 term = b->output(slot, i) * pool_harness::test_gain(part.on).left;
			slot_l += term;
			scale += std::fabs(term);
		});
		m.bank_order_differs += (m.left[i] != want_l[i] || right[i] != want_r[i]) ? 1 : 0;
		if (scale > 0.f) {
			m.worst_against_slot_order = std::max(m.worst_against_slot_order, std::fabs(m.left[i] - slot_l) / scale);
		}
	}
	return m;
}

} // namespace

// clang-format off
describe voice_pool_spec_body("float voice pool", ${
	it("moves a part's own state with it through every re-lay, admission and a part running ahead", _ {
		TaggedPool pool;
		pool.set_shared(kShared);
		std::size_t lost = 0;
		std::size_t calls = 0;
		const auto controls = [&](const auto& parts, auto& blocks, auto& state, auto /*settings*/) {
			++calls;
			for (std::size_t k = 0; k < parts.size(); ++k) {
				if (parts[k] == nullptr) {
					continue;
				}
				const auto voice = static_cast<f32>(parts[k]->voice);
				const f32 owner = lane_value(state.owner, k);
				const f32 seen = lane_value(state.blocks, k);
				lost += (seen > 0.f && owner != voice) || (seen == 0.f && owner != 0.f) ? 1 : 0;
				set_lane_value(state.owner, k, voice);
				set_lane_value(state.blocks, k, seen + 1.f);
				set_lane_value(std::get<0>(blocks).step, k, parts[k]->on.note * 0.001f);
				set_lane_value(std::get<1>(blocks).gain, k, 1.f);
			}
		};
		std::array<f32, 32> left{};
		std::array<f32, 32> right{};
		relay_script(pool, [&](std::size_t) {
			pool.render_into(kBlock, controls, [](const TaggedVoices::Part&) { return StereoGain{.left = 1.f, .right = 1.f}; },
			                 left, right);
		});
		expect(calls).to_be_greater_than(std::size_t{40});
		expect(lost).to_equal(std::size_t{0});
	});

	it("renders a bank-form controls and gain exactly as the per-part forms", _ {
		TaggedPool bank_pool;
		TaggedPool part_pool;
		bank_pool.set_shared(kShared);
		part_pool.set_shared(kShared);
		const auto bank_controls = [](const auto& parts, auto& blocks, auto& /*state*/, auto /*settings*/) {
			for (std::size_t k = 0; k < parts.size(); ++k) {
				if (parts[k] != nullptr) {
					set_lane_value(std::get<0>(blocks).step, k, parts[k]->on.note * 0.001f);
					set_lane_value(std::get<1>(blocks).gain, k, 1.f + (static_cast<f32>(parts[k]->on.unison_part) * 0.25f));
				}
			}
		};
		const auto part_controls = [](const TaggedVoices::Part& part, TaggedVoices::Blocks& blocks) {
			std::get<0>(blocks).step = part.on.note * 0.001f;
			std::get<1>(blocks).gain = 1.f + (static_cast<f32>(part.on.unison_part) * 0.25f);
		};
		const auto gain_of = [](const TaggedVoices::Part& part) {
			return StereoGain{.left = 0.5f + (part.on.note * 0.001f), .right = 0.7f};
		};
		const auto bank_gain = [&](const auto& parts, const auto& /*state*/) {
			std::array<StereoGain, std::tuple_size_v<std::remove_cvref_t<decltype(parts)>>> out{};
			for (std::size_t k = 0; k < parts.size(); ++k) {
				if (parts[k] != nullptr) {
					out[k] = gain_of(*parts[k]);
				}
			}
			return out;
		};
		std::vector<f32> a(40 * kBlock * 2);
		std::vector<f32> b(40 * kBlock * 2);
		relay_script(bank_pool, [&](std::size_t blk) {
			bank_pool.render_into(kBlock, bank_controls, bank_gain, std::span{a}.subspan(blk * kBlock * 2, kBlock),
			                      std::span{a}.subspan((blk * kBlock * 2) + kBlock, kBlock));
		});
		relay_script(part_pool, [&](std::size_t blk) {
			part_pool.render_into(kBlock, part_controls, gain_of, std::span{b}.subspan(blk * kBlock * 2, kBlock),
			                      std::span{b}.subspan((blk * kBlock * 2) + kBlock, kBlock));
		});
		std::size_t differ = 0;
		f32 top = 0.f;
		for (std::size_t i = 0; i < a.size(); ++i) {
			differ += std::bit_cast<uint32_t>(a[i]) != std::bit_cast<uint32_t>(b[i]) ? 1 : 0;
			top = std::max(top, std::abs(a[i]));
		}
		expect(differ).to_equal(std::size_t{0});
		expect(top).to_be_greater_than(0.f);
	});

	deluge::dsp::fp::FlushToZero ftz;
	context("the fake chain", _ {
		it("ramps, gates on velocity and releases to silence", _ {
			using pool_fake::Gate;
			using pool_fake::Ramp;
			const Ramp::Shared ramp_shared{};
			const Gate::Shared gate_shared{.release_samples = 3.f};
			const NoteOn on{.note = 60.f, .velocity = 0.5f};
			const auto rc = Ramp::coefficients(ramp_shared, on);
			auto rs = Ramp::start(ramp_shared, on);
			const auto gc = Gate::coefficients(gate_shared, on);
			auto gs = Gate::start(gate_shared, on);
			std::array<deluge::dsp::f32, 4> io{};
			Ramp::render_block(ramp_shared, rc, Ramp::BlockT<deluge::dsp::f32>{.step = 1.f}, rs, std::span<deluge::dsp::f32>{io});
			Gate::render_block(gate_shared, gc, Gate::BlockT<deluge::dsp::f32>{.gain = 2.f}, gs, std::span<deluge::dsp::f32>{io});
			// value 1..4 plus offset 0.6 (note 60 · 0.01), times velocity 0.5 and gain 2.
			expect(io[0]).to_be_within(1e-6f).of(1.6f);
			expect(io[3]).to_be_within(1e-6f).of(4.6f);
			expect(rs.ticks).to_equal(uint32_t{4});
			expect(Gate::finished(gs)).to_equal(false);
			Gate::release(gate_shared, gc, gs, 0);
			Gate::render_block(gate_shared, gc, Gate::BlockT<deluge::dsp::f32>{.gain = 2.f}, gs, std::span<deluge::dsp::f32>{io});
			expect(io[2]).not_().to_equal(0.f); // the third sample still sounds
			expect(io[3]).to_equal(0.f);        // three samples after the release it is silent
			expect(Gate::finished(gs)).to_equal(true);
		});
	});
	context("placement and render", _ {
		it("renders one part in a Mono bank equal to the part alone", _ {
			Harness h;
			std::ignore = h.pool.note_on({.note = 60.f, .velocity = 0.8f}, 1);
			for (int b = 0; b < 4; ++b) { h.block(); }
			expect(h.pool.shapes() == shapes_for(1)).to_equal(true);
			expect(h.compared).to_equal(std::size_t{4 * kBlock});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("grows through Poly2, Poly4 and two banks with every part equal to itself alone", _ {
			Harness h;
			uint32_t order = 1;
			for (int b = 0; b < 12; ++b) {
				if (b % 2 == 0) { std::ignore = h.pool.note_on({.note = 48.f + static_cast<f32>(b), .velocity = 0.6f}, order++); }
				h.block();
			}
			expect(h.pool.live_parts()).to_equal(std::size_t{6});
			expect(h.pool.shapes() == shapes_for(6)).to_equal(true);
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("moves lanes only when the shapes change", _ {
			Harness h;
			std::ignore = h.pool.note_on({.note = 60.f}, 1);
			std::ignore = h.pool.note_on({.note = 62.f}, 2);
			for (int b = 0; b < 5; ++b) { h.block(); }
			expect(h.pool.moved_lanes()).to_equal(std::size_t{0}); // both placed at once: no move
			std::ignore = h.pool.note_on({.note = 64.f}, 3);
			h.block(); // Poly2 → Poly4: both parts move
			expect(h.pool.moved_lanes()).to_equal(std::size_t{2});
			std::ignore = h.pool.note_on({.note = 65.f}, 4);
			h.block(); // the parked lane fills: no move
			expect(h.pool.moved_lanes()).to_equal(std::size_t{2});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("places a voice's unison parts across banks", _ {
			Harness h;
			std::ignore = h.pool.note_on({.note = 60.f, .unison_count = 3}, 1);
			h.block();
			std::ignore = h.pool.note_on({.note = 64.f, .unison_count = 3}, 2);
			h.block();
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{6});
			expect(h.pool.shapes() == shapes_for(6)).to_equal(true);
			expect(h.mismatches).to_equal(std::size_t{0});
		});
	});
	context("release, retire, steals and culls", _ {
		it("retires a released part when its gate finishes, and shrinks the banks", _ {
			Harness h;
			const auto a = h.pool.note_on({.note = 60.f}, 1);
			std::ignore = h.pool.note_on({.note = 64.f}, 2);
			h.block();
			expect(h.pool.shapes() == shapes_for(2)).to_equal(true);
			h.release(a);
			h.block(); // release 40 samples: still sounding after one 32-sample block
			expect(h.pool.live_parts()).to_equal(std::size_t{2});
			h.block(); // finishes during this block
			h.block(); // retired at this edge
			expect(h.pool.live_parts()).to_equal(std::size_t{1});
			expect(h.pool.shapes() == shapes_for(1)).to_equal(true);
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("steals the oldest released voice first and fades it one block in a slot of its own, the new note starting", _ {
			Harness h;
			uint32_t order = 1;
			std::vector<Pool::VoiceId> voices;
			for (int v = 0; v < 16; ++v) { voices.push_back(h.pool.note_on({.note = 40.f + static_cast<f32>(v)}, order++)); }
			h.block();
			h.release(voices[5]);
			h.block();
			const auto late = h.pool.note_on({.note = 90.f}, order++);
			expect(h.pool.committed_parts()).to_equal(std::size_t{16});
			bool five_leaving = false;
			h.pool.for_each_part([&](std::size_t, const Pool::Part& p) { if (p.voice == voices[5]) { five_leaving = p.leaving; } });
			expect(five_leaving).to_equal(true);
			h.block(); // voice 5 fades over this block; the new note starts
			bool late_live = false;
			h.pool.for_each_part([&](std::size_t, const Pool::Part& p) { if (p.voice == late) { late_live = true; } });
			expect(late_live).to_equal(true);
			h.block(); // voice 5 retired at this edge
			late_live = false;
			bool five_live = false;
			h.pool.for_each_part([&](std::size_t, const Pool::Part& p) {
				if (p.voice == late) { late_live = true; }
				if (p.voice == voices[5]) { five_live = true; }
			});
			expect(late_live).to_equal(true);
			expect(five_live).to_equal(false);
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("steals the oldest held voice when none is released, all its unison parts together", _ {
			Harness h;
			uint32_t order = 1;
			const auto first = h.pool.note_on({.note = 40.f, .unison_count = 4}, order++);
			for (int v = 0; v < 12; ++v) { std::ignore = h.pool.note_on({.note = 50.f + static_cast<f32>(v)}, order++); }
			h.block();
			std::ignore = h.pool.note_on({.note = 90.f, .unison_count = 2}, order++);
			std::size_t leaving = 0;
			h.pool.for_each_part([&](std::size_t, const Pool::Part& p) {
				if (p.leaving) {
					++leaving;
					expect(p.voice).to_equal(first);
				}
			});
			expect(leaving).to_equal(std::size_t{4});
			h.block();
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{14});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("culls released voices first when the host asks", _ {
			Harness h;
			std::ignore = h.pool.note_on({.note = 60.f}, 1);
			const auto b = h.pool.note_on({.note = 62.f}, 2);
			std::ignore = h.pool.note_on({.note = 64.f}, 3);
			h.block();
			h.release(b);
			h.pool.cull(1);
			std::size_t leaving = 0;
			h.pool.for_each_part([&](std::size_t, const Pool::Part& p) {
				if (p.leaving) {
					++leaving;
					expect(p.voice).to_equal(b);
				}
			});
			expect(leaving).to_equal(std::size_t{1});
			h.block();
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{2});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
	});
	context("polyphony and fade slots", _ {
		it("plays the same over storage of its own as in an owned pool", _ {
			Pool owned;
			HeapPool heap{16};
			owned.set_shared(kShared);
			heap.pool.set_shared(kShared);
			uint32_t order = 1;
			std::size_t differ = 0;
			for (int b = 0; b < 24; ++b) {
				if (b % 3 == 0) {
					const NoteOn on{.note = 40.f + static_cast<f32>(b), .velocity = 0.7f, .unison_count = 2};
					std::ignore = owned.note_on(on, order);
					std::ignore = heap.pool.note_on(on, order++);
				}
				owned.render(kBlock, fake_controls);
				heap.pool.render(kBlock, fake_controls);
				owned.for_each_part([&](std::size_t slot, const Pool::Part& /*part*/) {
					for (std::size_t i = 0; i < kBlock; ++i) {
						differ += owned.output(slot, i) != heap.pool.output(slot, i) ? 1 : 0;
					}
				});
			}
			expect(owned.live_parts()).to_equal(heap.pool.live_parts());
			expect(owned.live_parts()).to_be_greater_than(std::size_t{4});
			expect(differ).to_equal(std::size_t{0});
		});
		it("steals at its own polyphony", _ {
			HeapPool heap{3};
			heap.pool.set_shared(kShared);
			const auto first = heap.pool.note_on({.note = 60.f}, 1);
			std::ignore = heap.pool.note_on({.note = 62.f}, 2);
			std::ignore = heap.pool.note_on({.note = 64.f}, 3);
			heap.pool.render(kBlock, fake_controls);
			std::ignore = heap.pool.note_on({.note = 65.f}, 4);
			std::size_t leaving = 0;
			heap.pool.for_each_part([&](std::size_t, const HeapPool::Pool::Part& p) {
				if (p.leaving) {
					++leaving;
					expect(p.voice).to_equal(first);
				}
			});
			expect(heap.pool.polyphony()).to_equal(std::size_t{3});
			expect(heap.pool.capacity()).to_equal(std::size_t{3} + kFadeSlots);
			expect(leaving).to_equal(std::size_t{1});
		});
		it("needs more storage for more polyphony", _ {
			using Heap = HeapPool::Pool;
			expect(Heap::storage_bytes(4)).to_be_less_than(Heap::storage_bytes(8));
			expect(Heap::storage_bytes(1)).to_be_less_than(Heap::storage_bytes(2));
		});
		it("starts a stealing note at its own edge while the stolen part fades", _ {
			HeapPool heap{2};
			heap.pool.set_shared(kShared);
			const auto first = heap.pool.note_on({.note = 60.f}, 1);
			std::ignore = heap.pool.note_on({.note = 62.f}, 2);
			heap.pool.render(kBlock, fake_controls);
			const auto third = heap.pool.note_on({.note = 64.f, .offset = 5}, 3);
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.live_parts()).to_equal(std::size_t{3});
			std::size_t leaving = 0;
			bool third_live = false;
			heap.pool.for_each_part([&](std::size_t, const HeapPool::Pool::Part& p) {
				leaving += p.leaving ? 1 : 0;
				third_live = third_live || p.voice == third;
				if (p.leaving) {
					expect(p.voice).to_equal(first);
				}
			});
			expect(leaving).to_equal(std::size_t{1});
			expect(third_live).to_equal(true);
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.live_parts()).to_equal(std::size_t{2});
			expect(heap.pool.retired_voices().size()).to_equal(std::size_t{1});
		});
		it("refuses a note only when it could not name every voice dropped before it started", _ {
			HeapPool heap{1};
			heap.pool.set_shared(kShared);
			std::vector<uint32_t> voices;
			for (uint32_t k = 0; k < 12; ++k) { // a twelve-note chord into one voice, in one block
				voices.push_back(heap.pool.note_on({.note = 50.f + static_cast<f32>(k)}, k + 1));
			}
			const auto refused = static_cast<std::size_t>(std::ranges::count(voices, 0U));
			expect(refused).to_equal(std::size_t{2}); // each note drops the last; the room for naming them runs out
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.retired_voices().size()).to_equal(std::size_t{12} - refused - 1);
			expect(heap.pool.live_parts()).to_equal(std::size_t{1});
		});
		it("drops a waiting note left with no slot when it is faded, or when its choke lands before a slot does", _ {
			for (const bool choke : {false, true}) {
				HeapPool heap{5};
				heap.pool.set_shared(kShared);
				for (uint32_t k = 0; k < 5; ++k) {
					std::ignore = heap.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
				}
				heap.pool.render(kBlock, fake_controls);
				std::array<uint32_t, 5> fresh{};
				for (uint32_t k = 0; k < 5; ++k) {
					fresh[k] = heap.pool.note_on({.note = 70.f + static_cast<f32>(k), .offset = choke ? 10U : 0U}, k + 6);
				}
				if (choke) {
					heap.pool.fade(fresh[4], 20); // after it would start: it waits choked, finds no slot, is dropped
				}
				heap.pool.render(kBlock, fake_controls); // five fading, four started
				if (!choke) {
					heap.pool.fade(fresh[4]); // still waiting for a slot: dropped
				}
				heap.pool.render(kBlock, fake_controls);
				const auto retired = heap.pool.retired_voices();
				expect(std::ranges::count(retired, fresh[4])).to_equal(std::ptrdiff_t{1});
				bool fifth_live = false;
				heap.pool.for_each_part([&](std::size_t, const HeapPool::Pool::Part& p) { fifth_live = fifth_live || p.voice == fresh[4]; });
				expect(fifth_live).to_equal(false);
			}
		});
		it("starts a note a block late when every fade slot is taken", _ {
			HeapPool heap{5};
			heap.pool.set_shared(kShared);
			for (uint32_t k = 0; k < 5; ++k) {
				std::ignore = heap.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
			}
			heap.pool.render(kBlock, fake_controls);
			std::array<uint32_t, 5> fresh{};
			for (uint32_t k = 0; k < 5; ++k) {
				fresh[k] = heap.pool.note_on({.note = 70.f + static_cast<f32>(k)}, k + 6); // each steals one
			}
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.live_parts()).to_equal(std::size_t{9}); // five fading, four started: the fifth waits
			bool fifth_live = false;
			heap.pool.for_each_part([&](std::size_t, const HeapPool::Pool::Part& p) { fifth_live = fifth_live || p.voice == fresh[4]; });
			expect(fifth_live).to_equal(false);
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.live_parts()).to_equal(std::size_t{5});
			heap.pool.for_each_part([&](std::size_t, const HeapPool::Pool::Part& p) { fifth_live = fifth_live || p.voice == fresh[4]; });
			expect(fifth_live).to_equal(true);
		});
	});
	context("retired voices, one voice's fade and the stereo mix", _ {
		it("names a voice as retired at the edge its last part leaves", _ {
			Pool pool;
			pool.set_shared(kShared);
			const auto a = pool.note_on({.note = 60.f, .unison_count = 2}, 1);
			std::ignore = pool.note_on({.note = 64.f}, 2);
			pool.render(kBlock, fake_controls);
			expect(pool.retired_voices().size()).to_equal(std::size_t{0});
			pool.release(a);
			int blocks = 0;
			while (pool.retired_voices().empty() && blocks < 64) {
				pool.render(kBlock, fake_controls);
				++blocks;
			}
			expect(pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(pool.retired_voices()[0]).to_equal(a);
			expect(pool.live_parts()).to_equal(std::size_t{1});
			pool.render(kBlock, fake_controls);
			expect(pool.retired_voices().size()).to_equal(std::size_t{0});
		});
		it("fades one voice over a block and retires it, the others playing on", _ {
			Pool pool;
			pool.set_shared(kShared);
			const auto a = pool.note_on({.note = 60.f}, 1);
			const auto b = pool.note_on({.note = 64.f}, 2);
			pool.render(kBlock, fake_controls);
			pool.fade(a);
			bool a_leaving = false;
			pool.for_each_part([&](std::size_t, const Pool::Part& p) { if (p.voice == a) { a_leaving = p.leaving; } });
			expect(a_leaving).to_equal(true);
			pool.render(kBlock, fake_controls); // the fade block
			pool.render(kBlock, fake_controls); // retired at this edge
			expect(pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(pool.retired_voices()[0]).to_equal(a);
			bool b_live = false;
			pool.for_each_part([&](std::size_t, const Pool::Part& p) { if (p.voice == b) { b_live = true; } });
			expect(b_live).to_equal(true);
		});
		it("names every voice gone at one edge, dropped and finished alike, in a full pool", _ {
			HeapPool heap{4};
			heap.pool.set_shared(kShared); // a fade is the block
			std::array<uint32_t, 4> held{};
			for (uint32_t k = 0; k < 4; ++k) {
				held[k] = heap.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
			}
			heap.pool.render(kBlock, fake_controls);
			for (uint32_t k = 0; k < 4; ++k) {
				heap.pool.fade(held[k]); // fade over the next block, then retire
			}
			std::array<uint32_t, 4> waiting{};
			for (uint32_t k = 0; k < 4; ++k) {
				waiting[k] = heap.pool.note_on({.note = 70.f + static_cast<f32>(k), .offset = kBlock + 8}, k + 5);
			}
			heap.pool.render(kBlock, fake_controls); // the fades render; the new notes wait for their sample
			for (uint32_t k = 0; k < 4; ++k) {
				heap.pool.fade(waiting[k]); // dropped before they start
			}
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.retired_voices().size()).to_equal(std::size_t{8});
		});
		it("names a voice that was dropped before it started", _ {
			HeapPool heap{1};
			heap.pool.set_shared(kShared);
			const auto first = heap.pool.note_on({.note = 60.f}, 1);
			const auto second = heap.pool.note_on({.note = 62.f}, 2); // steals the first while it waits
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(heap.pool.retired_voices()[0]).to_equal(first);
			heap.pool.fade(second);
			heap.pool.render(kBlock, fake_controls);
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(heap.pool.retired_voices()[0]).to_equal(second);
		});
		it("holds a leaving part until its fade has finished, however short the blocks", _ {
			Pool pool;
			pool.set_shared(kShared);
			pool.set_fade_samples(8.f);
			const auto a = pool.note_on({.note = 60.f}, 1);
			pool.render(kBlock, fake_controls);
			pool.fade(a);
			pool.render(4, fake_controls); // half the fade
			pool.render(4, fake_controls); // the part was still sounding at this edge: kept
			expect(pool.live_parts()).to_equal(std::size_t{1});
			pool.render(4, fake_controls); // the fade finished in the last block: retired at this edge
			expect(pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(pool.live_parts()).to_equal(std::size_t{0});
		});
		it("renders into stereo as it renders, bank by bank with lanes in order, exactly", _ {
			for (const std::size_t parts : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{5}, std::size_t{9}}) {
				const Mixed m = mixed(parts);
				expect(m.bank_order_differs).to_equal(std::size_t{0});
				expect(m.left[kBlock - 1]).not_().to_equal(0.f);
			}
		});
		it("stays within 2^-22 of the slot-order sum in every packing", _ {
			for (const std::size_t parts : {std::size_t{2}, std::size_t{3}, std::size_t{5}, std::size_t{9}}) {
				expect(mixed(parts).worst_against_slot_order).to_be_less_than(0x1p-22f);
			}
		});
		it("adds nothing for a parked lane, whatever the lane renders", _ {
			// Three parts: one Poly4 bank with one lane parked. The Ramp alone, biased, renders the bias in its parked
			// lane (a stage that broke the silence contract); the sum is still the three parts' alone.
			using Biased = FakePool<Ramp>;
			const Mixed m = mixed<Biased>(3, Biased::Shared{Ramp::Shared{.scale = 0.5f, .bias = 0.75f}});
			expect(m.parked_lanes).to_equal(std::size_t{1});
			expect(m.bank_order_differs).to_equal(std::size_t{0});
		});
		it("renders into stereo after a block-only last stage, from its buffer", _ {
			for (const std::size_t parts : {std::size_t{1}, std::size_t{3}, std::size_t{5}}) {
				expect(mixed<FakePool<BlockOnly<Ramp>, BlockOnly<Gate>>>(parts).bank_order_differs)
				    .to_equal(std::size_t{0});
			}
		});
	});
	context("cost", _ {
		it("reports the banks it renders and the change a part more or fewer makes", _ {
			Pool pool{CostTable{.mono = 95.f, .poly2 = 120.f, .poly4 = 200.f}};
			pool.set_shared({});
			std::ignore = pool.note_on({.note = 60.f}, 1);
			pool.render(kBlock, fake_controls);
			expect(pool.cost()).to_equal(95.f);
			expect(pool.marginal_cost(1)).to_equal(25.f);  // Mono → Poly2
			expect(pool.marginal_cost(3)).to_equal(105.f); // Mono → Poly4
			expect(pool.saving(1)).to_equal(95.f);
			std::ignore = pool.note_on({.note = 62.f}, 2);
			std::ignore = pool.note_on({.note = 64.f}, 3);
			std::ignore = pool.note_on({.note = 65.f}, 4);
			std::ignore = pool.note_on({.note = 67.f}, 5);
			pool.render(kBlock, fake_controls);
			expect(pool.cost()).to_equal(295.f);         // Poly4 + Mono
			expect(pool.saving(1)).to_equal(95.f);        // → Poly4
			expect(pool.marginal_cost(1)).to_equal(25.f); // → Poly4 + Poly2
		});
	});

	context("pool-owned fades", _ {
		it("fades a part out by its ramp, on its sample", _ {
			pool_harness::Harness<Pool, kBlock> h{kShared, fake_controls, 16.f};
			auto plain = std::make_unique<Pool>();
			plain->set_shared(kShared);
			const auto v = h.pool.note_on({.note = 60.f}, 1);
			std::ignore = plain->note_on({.note = 60.f}, 1);
			h.block();
			plain->render(kBlock, fake_controls);
			h.fade(v, 20);
			h.block();
			plain->render(kBlock, fake_controls);
			std::size_t differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				const f32 r = i < 20 ? 1.f : std::max(1.f - (static_cast<f32>(i - 20) / 16.f), 0.f);
				differ += h.pool.output(0, i) != plain->output(0, i) * r ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
			h.block(); // 16 samples from 20 end at the next block's sample 4
			expect(h.pool.output(0, 3)).not_().to_equal(0.f);
			expect(h.pool.output(0, 4)).to_equal(0.f);
			expect(h.pool.live_parts()).to_equal(std::size_t{1});
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{0});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("fades across blocks shorter than the fade", _ {
			pool_harness::Harness<Pool, 5> h{kShared, fake_controls, 16.f};
			const auto v = h.pool.note_on({.note = 60.f}, 1);
			h.block();
			h.fade(v);
			for (int b = 0; b < 4; ++b) { // 20 samples: the fade ends in the fourth
				h.block();
				expect(h.pool.live_parts()).to_equal(std::size_t{1});
			}
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{0});
			expect(h.compared).to_equal(std::size_t{25});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("fades a chain with no amplifier stage, and retires it", _ {
			using Bare = FakePool<Ramp>;
			pool_harness::Harness<Bare, kBlock> h{Bare::Shared{Ramp::Shared{.scale = 0.5f}}, any_controls<Bare::Part, Bare::Blocks>};
			for (uint32_t k = 0; k < 16; ++k) {
				std::ignore = h.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
			}
			h.block();
			const auto last = h.pool.note_on({.note = 40.f}, 17); // steals the oldest, which fades in a slot of its own
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{17});
			h.block();
			expect(h.pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(h.pool.live_parts()).to_equal(std::size_t{16});
			bool last_live = false;
			h.pool.for_each_part([&](std::size_t, const Bare::Part& p) { last_live = last_live || p.voice == last; });
			expect(last_live).to_equal(true);
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("ramps bit for bit fused and stage by stage, into its banks and into stereo", _ {
			for (const bool both : {false, true}) {
				pool_harness::Twin<FakePool<Ramp, Gate>, FakePool<BlockOnly<Ramp>, BlockOnly<Gate>>, kBlock,
				                   decltype(kAnyControls)>
				    h{kFakeShared, kAnyControls};
				h.mix_both = both;
				h.pool.a->set_fade_samples(12.f);
				h.pool.b->set_fade_samples(12.f);
				std::array<uint32_t, 16> v{};
				for (uint32_t k = 0; k < 16; ++k) {
					v[k] = h.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
				}
				h.block();
				h.pool.fade(v[5], 3);
				h.pool.fade(v[9], 9);
				std::ignore = h.pool.note_on({.note = 40.f}, 17); // steals v[0]
				for (int b = 0; b < 4; ++b) {
					h.block();
				}
				expect(h.compared).to_be_greater_than(std::size_t{100});
				expect(h.differing).to_equal(std::size_t{0});
				expect(h.pool.layout_differs).to_equal(std::size_t{0});
			}
		});
	});

	context("mix gains", _ {
		it("knows each live part's slot", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			for (uint32_t k = 0; k < 5; ++k) {
				std::ignore = pool->note_on({.note = 50.f + static_cast<f32>(k)}, k + 1);
			}
			pool->render(kBlock, fake_controls);
			std::size_t wrong = 0;
			pool->for_each_part([&](std::size_t slot, const Pool::Part& p) { wrong += pool->slot_of(p) != slot ? 1 : 0; });
			expect(wrong).to_equal(std::size_t{0});
		});
		it("glides a part's gains across a block from its last, taking its first at once", _ {
			auto mixed = std::make_unique<Pool>();
			auto kept = std::make_unique<Pool>();
			mixed->set_shared(kShared);
			kept->set_shared(kShared);
			std::ignore = mixed->note_on({.note = 60.f}, 1);
			std::ignore = kept->note_on({.note = 60.f}, 1);
			f32 level = 0.5f;
			const auto gain = [&](const Pool::Part&) { return StereoGain{.left = level, .right = 2.f * level}; };
			std::vector<f32> l(kBlock);
			std::vector<f32> r(kBlock);
			const auto block = [&]() {
				std::ranges::fill(l, 0.f);
				std::ranges::fill(r, 0.f);
				mixed->render_into(kBlock, fake_controls, gain, l, r);
				kept->render(kBlock, fake_controls);
			};
			const auto differ = [&](const auto& left_gain) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
				std::size_t n = 0;
				for (std::size_t i = 0; i < kBlock; ++i) {
					n += l[i] != kept->output(0, i) * left_gain(i) ? 1 : 0;
				}
				return n;
			};
			block(); // the first block: 0.5 at once
			expect(differ([](std::size_t) { return 0.5f; })).to_equal(std::size_t{0});
			level = 1.f;
			block(); // 0.5 → 1 across the block
			const f32 step = (1.f - 0.5f) / static_cast<f32>(kBlock);
			std::vector<f32> gains(kBlock);
			f32 g = 0.5f;
			for (std::size_t i = 0; i < kBlock; ++i) { // the gain moves by its step after each sample
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
				gains[i] = g;
				g = g + step;
			}
			expect(differ([&](std::size_t i) { return gains[i]; })).to_equal(std::size_t{0});
			expect(l[kBlock - 1]).not_().to_equal(kept->output(0, kBlock - 1));
			block(); // held at 1
			expect(differ([](std::size_t) { return 1.f; })).to_equal(std::size_t{0});
		});
		it("reads a bank's gains after writing its controls", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			std::ignore = pool->note_on({.note = 60.f}, 1);
			int controls_calls = 0;
			int gains_read_after = 0;
			std::vector<f32> l(kBlock);
			std::vector<f32> r(kBlock);
			for (int b = 0; b < 3; ++b) {
				const int before = controls_calls;
				pool->render_into(
				    kBlock, [&](const Pool::Part& p, Pool::Blocks& blocks) { fake_controls(p, blocks); ++controls_calls; },
				    [&](const Pool::Part&) {
					    gains_read_after += controls_calls > before ? 1 : 0;
					    return StereoGain{};
				    },
				    l, r);
			}
			expect(gains_read_after).to_equal(3);
		});
		it("glides bit for bit fused and stage by stage, parts starting mid-block and crossfades too", _ {
			pool_harness::Twin<FakePool<Ramp, Countdown, Gate>,
			                   FakePool<BlockOnly<Ramp>, BlockOnly<Countdown>, BlockOnly<Gate>>, kBlock, decltype(kAnyControls)>
			    h{kCountdownShared, kAnyControls};
			h.mix_both = true;
			uint32_t order = 0;
			for (int b = 0; b < 12; ++b) {
				if (b < 8) {
					std::ignore = h.pool.note_on({.note = 55.f + static_cast<f32>(b), .offset = b % 2 == 0 ? 0U : 11U}, ++order);
				}
				h.gain_scale = 0.5f + (0.1f * static_cast<f32>(b % 4));
				if (b % 5 == 4) { // a crossfade's old side mixes through the same gliding gains
					auto flipped = kCountdownShared;
					std::get<0>(flipped).scale = b % 2 == 0 ? -0.25f : 0.5f;
					h.set_shared(flipped);
				}
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{300});
			expect(h.differing).to_equal(std::size_t{0});
		});
	});

	context("crossfade", _ {
		it("crosses a held part over one block from the old Shared to the new, its changed stage started afresh", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			const NoteOn on{.note = 60.f, .velocity = 0.8f};
			std::ignore = pool->note_on(on, 1);
			Solo solo{kShared, on};
			Pool::Blocks blocks{};
			fake_controls(Pool::Part{.on = on}, blocks);
			for (int b = 0; b < 2; ++b) {
				pool->render(kBlock, fake_controls);
				std::ignore = solo.block(blocks);
			}
			pool->set_shared(kFlipped);
			pool->render(kBlock, fake_controls);
			auto old = solo.crossing_out(static_cast<f32>(kBlock));
			auto fresh = solo.crossed(kFlipped, {}, on, static_cast<f32>(kBlock));
			const auto a = old.block(blocks);
			const auto b = fresh.block(blocks);
			std::size_t differ = 0;
			std::size_t apart = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += pool->output(0, i) != b[i] + a[i] ? 1 : 0;
				apart += a[i] != b[i] ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
			expect(apart).to_be_greater_than(kBlock / 2); // the two sides differ
			// The next block is the new side alone, its Gate carried from before the change
			pool->render(kBlock, fake_controls);
			const auto c = fresh.block(blocks);
			differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += pool->output(0, i) != c[i] ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
		});
		it("starts a part admitted at the change's edge under the new Shared without a ramp, in a crossing bank or its own", _ {
			for (const uint32_t held : {3U, 4U}) { // the new part joins the crossing Poly4 bank, or a Mono bank alone
				auto pool = std::make_unique<Pool>();
				pool->set_shared(kShared);
				for (uint32_t k = 0; k < held; ++k) {
					std::ignore = pool->note_on({.note = 50.f + static_cast<f32>(k)}, k + 1);
				}
				pool->render(kBlock, fake_controls);
				pool->set_shared(kFlipped);
				const NoteOn on{.note = 70.f, .velocity = 0.6f};
				const auto fresh = pool->note_on(on, held + 1);
				pool->render(kBlock, fake_controls);
				Solo solo{kFlipped, on};
				Pool::Blocks blocks{};
				fake_controls(Pool::Part{.on = on}, blocks);
				const auto want = solo.block(blocks);
				std::size_t differ = 0;
				pool->for_each_part([&](std::size_t slot, const Pool::Part& p) {
					if (p.voice == fresh) {
						for (std::size_t i = 0; i < kBlock; ++i) {
							differ += pool->output(slot, i) != want[i] ? 1 : 0;
						}
					}
				});
				expect(differ).to_equal(std::size_t{0});
				expect(want[kBlock - 1]).not_().to_equal(0.f);
			}
		});
		it("crosses over again when the Shared changes the next block too", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			const NoteOn on{.note = 62.f, .velocity = 0.7f};
			std::ignore = pool->note_on(on, 1);
			Solo solo{kShared, on};
			Pool::Blocks blocks{};
			fake_controls(Pool::Part{.on = on}, blocks);
			pool->render(kBlock, fake_controls);
			std::ignore = solo.block(blocks);
			pool->set_shared(kFlipped);
			pool->render(kBlock, fake_controls);
			auto first = solo.crossed(kFlipped, {}, on, static_cast<f32>(kBlock));
			std::ignore = solo.crossing_out(static_cast<f32>(kBlock)).block(blocks);
			std::ignore = first.block(blocks);
			auto again = kShared;
			std::get<0>(again).scale = 2.f;
			pool->set_shared(again);
			pool->render(kBlock, fake_controls);
			const auto a = first.crossing_out(static_cast<f32>(kBlock)).block(blocks);
			const auto b = first.crossed(again, {}, on, static_cast<f32>(kBlock)).block(blocks);
			std::size_t differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += pool->output(0, i) != b[i] + a[i] ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
		});
		it("starts a part still to run ahead under the new Shared, its changed stages afresh", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			const NoteOn on{.note = 60.f, .velocity = 0.8f, .offset = kBlock + 8};
			const auto v = pool->note_on(on, 1);
			pool->render(kBlock, fake_controls); // admitted, waiting for sample 8 of the next block
			pool->release(v, 20);                // its own sample 12, armed under the old Shared
			pool->set_shared(kFlipped);
			pool->render(kBlock, fake_controls); // runs ahead under the new one
			pool->render(kBlock, fake_controls); // placed
			Solo solo{kFlipped, on};
			solo.release(12);
			Pool::Blocks blocks{};
			fake_controls(Pool::Part{.on = on}, blocks);
			std::ignore = solo.block(blocks, kBlock - 8);
			const auto want = solo.block(blocks);
			std::size_t differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += pool->output(0, i) != want[i] ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
			expect(want[0]).not_().to_equal(0.f);
		});
		it("releases a restarted stage again on its own sample when its note is off", _ {
			auto changed = kFlipped;
			std::get<1>(changed).release_samples = 25.f; // the Gate's code path changes too
			for (const uint32_t at : {0U, 4U}) {
				auto pool = std::make_unique<Pool>();
				pool->set_shared(kShared);
				const NoteOn on{.note = 60.f, .velocity = 0.8f};
				const auto v = pool->note_on(on, 1);
				Solo solo{kShared, on};
				Pool::Blocks blocks{};
				fake_controls(Pool::Part{.on = on}, blocks);
				pool->render(kBlock, fake_controls);
				std::ignore = solo.block(blocks);
				pool->release(v, at);
				solo.release(at);
				pool->set_shared(changed);
				pool->render(kBlock, fake_controls);
				const auto a = solo.crossing_out(static_cast<f32>(kBlock)).block(blocks);
				const auto b = solo.crossed(changed, {}, on, static_cast<f32>(kBlock), at).block(blocks);
				std::size_t differ = 0;
				for (std::size_t i = 0; i < kBlock; ++i) {
					differ += pool->output(0, i) != b[i] + a[i] ? 1 : 0;
				}
				expect(differ).to_equal(std::size_t{0});
				expect(b[at + 24]).not_().to_equal(0.f); // the new release, 25 samples from its sample
				expect(b[at + 25]).to_equal(0.f);
			}
		});
		it("switches in place for a change the budget makes, as a Shared once switched", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			const NoteOn on{.note = 60.f, .velocity = 0.8f};
			std::ignore = pool->note_on(on, 1);
			Solo solo{kShared, on};
			Pool::Blocks blocks{};
			fake_controls(Pool::Part{.on = on}, blocks);
			pool->render(kBlock, fake_controls);
			std::ignore = solo.block(blocks);
			pool->set_shared(kFlipped, Change::InPlace);
			pool->render(kBlock, fake_controls);
			const auto want = solo.switched(kFlipped).block(blocks);
			std::size_t differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += pool->output(0, i) != want[i] ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
		});
		it("switches a leaving part in place, its fade going on", _ {
			Harness h;
			const auto v = h.pool.note_on({.note = 60.f}, 1);
			h.block();
			h.fade(v, 4);
			Solo leaving = h.solos.begin()->second; // faded from sample 4 by the harness
			h.pool.set_shared(kFlipped);
			h.pool.render(kBlock, fake_controls);
			Pool::Blocks blocks{};
			fake_controls(Pool::Part{.on = {.note = 60.f}}, blocks);
			const auto want = leaving.switched(kFlipped).block(blocks);
			std::size_t differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += h.pool.output(0, i) != want[i] ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
		});
		it("crosses over bit for bit fused and stage by stage, into its banks and into stereo", _ {
			for (const bool both : {false, true}) {
				pool_harness::Twin<FakePool<Ramp, Countdown, Gate>,
				                   FakePool<BlockOnly<Ramp>, BlockOnly<Countdown>, BlockOnly<Gate>>, kBlock,
				                   decltype(kAnyControls)>
				    h{kCountdownShared, kAnyControls};
				h.mix_both = both;
				auto flipped = kCountdownShared;
				std::get<0>(flipped).scale = -0.25f;
				uint32_t order = 0;
				for (int b = 0; b < 12; ++b) {
					if (b < 7) {
						std::ignore = h.pool.note_on({.note = 55.f + static_cast<f32>(b), .offset = b % 2 == 0 ? 0U : 9U}, ++order);
					}
					if (b % 3 == 2) {
						h.set_shared(b % 2 == 0 ? flipped : kCountdownShared);
					}
					h.block();
				}
				expect(h.compared).to_be_greater_than(std::size_t{200});
				expect(h.differing).to_equal(std::size_t{0});
				expect(h.pool.layout_differs).to_equal(std::size_t{0});
			}
		});
	});

	context("events on their sample", _ {
		it("releases a part on its sample", _ {
			Harness h;
			const auto voice = h.pool.note_on({.note = 60.f}, 1);
			h.block();
			h.block();
			h.release(voice, 20); // the Gate's 40-sample release from sample 20: silent from 60, the next block's 28
			h.block();
			h.block();
			expect(h.pool.output(0, 27)).not_().to_equal(0.f);
			expect(h.pool.output(0, 28)).to_equal(0.f);
			expect(h.compared).to_be_greater_than(std::size_t{100});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("fades a part on its sample", _ {
			Harness h;
			const auto voice = h.pool.note_on({.note = 60.f}, 1);
			h.block();
			h.fade(voice, 20); // the pool's 8-sample fade from sample 20: silent from 28
			h.block();
			expect(h.pool.output(0, 27)).not_().to_equal(0.f);
			expect(h.pool.output(0, 28)).to_equal(0.f);
			expect(h.mismatches).to_equal(std::size_t{0});
			h.block();
			expect(h.pool.live_parts()).to_equal(std::size_t{0});
		});
		it("releases and fades each lane of a bank on its own sample", _ {
			Harness h;
			std::array<Pool::VoiceId, 4> v{};
			for (uint32_t k = 0; k < 4; ++k) {
				v[k] = h.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
			}
			h.block();
			h.release(v[0], 3);
			h.release(v[1], 17);
			h.fade(v[2], 9);
			for (int b = 0; b < 4; ++b) {
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{300});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("fuses releases and fades at an offset as it renders them stage by stage", _ {
			pool_harness::Twin<FakePool<Ramp, Gate>, FakePool<BlockOnly<Ramp>, BlockOnly<Gate>>, kBlock,
			                   decltype(kAnyControls)>
			    h{kFakeShared, kAnyControls};
			std::array<uint32_t, 4> v{};
			for (uint32_t k = 0; k < 4; ++k) {
				v[k] = h.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
			}
			h.block();
			h.pool.release(v[0], 3);
			h.pool.fade(v[2], 9);
			for (int b = 0; b < 4; ++b) {
				h.block();
			}
			expect(h.differing).to_equal(std::size_t{0});
			expect(h.compared).to_be_greater_than(std::size_t{300});
		});
	});

	context("note offsets", _ {
		it("starts a part on its sample, from its first block", _ {
			for (const uint32_t k : {1U, 17U, 31U}) {
				auto pool = std::make_unique<Pool>();
				pool->set_shared(kShared);
				const NoteOn on{.note = 60.f, .velocity = 0.8f, .offset = k};
				std::ignore = pool->note_on(on, 1);
				std::vector<f32> left(kBlock, 0.f);
				std::vector<f32> right(kBlock, 0.f);
				pool->render_into(kBlock, fake_controls, [](const Pool::Part&) { return StereoGain{.left = 1.f, .right = 0.f}; },
				                  left, right);
				pool_harness::Solo<pool_fake::Chain, kBlock> solo{kShared, on};
				Pool::Blocks blocks{};
				fake_controls(Pool::Part{.on = on}, blocks);
				const auto want = solo.block(blocks, kBlock - k);
				std::size_t differ = 0;
				for (std::size_t i = 0; i < kBlock; ++i) {
					differ += left[i] != (i < k ? 0.f : want[i - k]) ? 1 : 0;
				}
				expect(differ).to_equal(std::size_t{0});
				expect(left[k]).not_().to_equal(0.f);
			}
		});
		it("plays on from its sample, every block after equal to the part alone", _ {
			for (const uint32_t k : {1U, 17U, 31U}) {
				Harness h;
				std::ignore = h.pool.note_on({.note = 60.f, .velocity = 0.8f, .offset = k}, 1);
				for (int b = 0; b < 4; ++b) {
					h.block();
				}
				expect(h.compared).to_equal(std::size_t{3 * kBlock});
				expect(h.mismatches).to_equal(std::size_t{0});
			}
		});
		it("renders a lone mid-block note once, in no bank until the next edge", _ {
			Pool pool{CostTable{.mono = 95.f, .poly2 = 120.f, .poly4 = 200.f}};
			pool.set_shared(kShared);
			std::ignore = pool.note_on({.note = 60.f, .offset = 10}, 1);
			pool.render(kBlock, fake_controls);
			expect(pool.cost()).to_equal(0.f); // no bank rendered
			expect(pool.live_parts()).to_equal(std::size_t{1});
			pool.render(kBlock, fake_controls);
			expect(pool.cost()).to_equal(95.f); // a Mono bank
		});
		it("starts a chord at mixed offsets, each part as itself alone", _ {
			Harness h;
			const std::array<uint32_t, 4> offsets{0, 5, 17, 29};
			for (uint32_t k = 0; k < 4; ++k) {
				std::ignore = h.pool.note_on({.note = 60.f + static_cast<f32>(k), .offset = offsets[k]}, k + 1);
			}
			for (int b = 0; b < 4; ++b) {
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{10 * kBlock});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("leaves held parts exact beside a start", _ {
			Harness h;
			for (uint32_t k = 0; k < 3; ++k) {
				std::ignore = h.pool.note_on({.note = 50.f + static_cast<f32>(k)}, k + 1);
			}
			h.block();
			std::ignore = h.pool.note_on({.note = 70.f, .offset = 13}, 4);
			for (int b = 0; b < 3; ++b) {
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{10 * kBlock});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("releases and fades a part in the block it starts", _ {
			Harness released;
			const auto r = released.pool.note_on({.note = 60.f, .offset = 10}, 1);
			released.release(r, 20);
			Harness faded;
			const auto f = faded.pool.note_on({.note = 60.f, .offset = 10}, 1);
			faded.fade(f, 20);
			for (int b = 0; b < 4; ++b) {
				released.block();
				faded.block();
			}
			expect(released.mismatches).to_equal(std::size_t{0});
			expect(released.compared).to_be_greater_than(std::size_t{kBlock - 1}); // it sounds into the next block
			expect(faded.mismatches).to_equal(std::size_t{0});
			// The first block, where both end or begin to: through the mix, against each one's Solo
			const NoteOn on{.note = 60.f, .offset = 10};
			expect(first_block_differs(on, [](Pool& p, Pool::VoiceId v, auto& solo) {
				p.release(v, 20);
				solo.release(10);
			})).to_equal(std::size_t{0});
			expect(first_block_differs(on, [](Pool& p, Pool::VoiceId v, auto& solo) {
				p.fade(v, 20);
				solo.fade(32.f, 10);
			})).to_equal(std::size_t{0});
			expect(released.pool.live_parts()).to_equal(std::size_t{0}); // its 40-sample release ran out
			expect(faded.pool.live_parts()).to_equal(std::size_t{0});
		});
		it("waits a block for an offset past it", _ {
			auto pool = std::make_unique<Pool>();
			pool->set_shared(kShared);
			std::ignore = pool->note_on({.note = 60.f, .offset = kBlock + 8}, 1);
			const auto gain = [](const Pool::Part&) { return StereoGain{.left = 1.f, .right = 0.f}; };
			std::vector<f32> left(kBlock, 0.f);
			std::vector<f32> right(kBlock, 0.f);
			pool->render_into(kBlock, fake_controls, gain, left, right);
			expect(std::ranges::count(left, 0.f)).to_equal(static_cast<std::ptrdiff_t>(kBlock));
			std::ranges::fill(left, 0.f);
			pool->render_into(kBlock, fake_controls, gain, left, right);
			expect(left[7]).to_equal(0.f);
			expect(left[8]).not_().to_equal(0.f);
		});
		it("drops a part choked before it starts, and plays one choked after until its fade", _ {
			Pool pool;
			pool.set_shared(kShared);
			const auto early = pool.note_on({.note = 60.f, .offset = 10}, 1);
			pool.fade(early, 5);
			pool.render(kBlock, fake_controls);
			expect(pool.live_parts()).to_equal(std::size_t{0});
			expect(pool.retired_voices().size()).to_equal(std::size_t{1});
			Harness h;
			const auto late = h.pool.note_on({.note = 60.f, .offset = 10}, 1);
			h.fade(late, 20);
			for (int b = 0; b < 3; ++b) {
				h.block();
			}
			expect(h.mismatches).to_equal(std::size_t{0});
			expect(h.pool.live_parts()).to_equal(std::size_t{0});
		});
	});

	context("note offsets: deferred starts, steals and chokes", _ {
		it("never overflows its waiting parts with chokes after their starts", _ {
			for (const std::size_t capacity : {std::size_t{1}, std::size_t{4}}) {
				HeapPool heap{capacity};
				heap.pool.set_shared(kShared);
				uint32_t order = 0;
				for (std::size_t k = 0; k < capacity; ++k) {
					const auto v = heap.pool.note_on({.note = 60.f, .offset = 10}, ++order);
					heap.pool.fade(v, 20); // starts at 10, fades from 20
				}
				const auto last = heap.pool.note_on({.note = 70.f, .offset = 30}, ++order); // steals a choked one
				heap.pool.render(kBlock, fake_controls);
				expect(heap.pool.live_parts()).to_equal(capacity);
				bool last_live = false;
				heap.pool.for_each_part([&](std::size_t, const Pool::Part& p) { last_live = last_live || p.voice == last; });
				expect(last_live).to_equal(true);
				expect(heap.pool.retired_voices().size()).to_equal(std::size_t{1}); // the choked one it took
			}
		});
		it("releases a deferred part on its own sample", _ {
			Harness h;
			const auto v = h.pool.note_on({.note = 60.f, .offset = kBlock + 8}, 1);
			h.block();                // it waits: starts at sample 8 of the next block
			h.release(v, 20);         // its own sample 12: the Gate's 40 samples run out at its 52, block 3's 28
			h.block();
			h.block();
			expect(h.pool.output(0, 27)).not_().to_equal(0.f);
			expect(h.pool.output(0, 28)).to_equal(0.f);
			expect(h.compared).to_equal(std::size_t{kBlock});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("drops a deferred part choked before its start", _ {
			Pool pool;
			pool.set_shared(kShared);
			const auto v = pool.note_on({.note = 60.f, .offset = kBlock + 8}, 1);
			pool.render(kBlock, fake_controls);
			pool.fade(v, 5); // before its sample 8
			expect(pool.live_parts()).to_equal(std::size_t{0});
			pool.render(kBlock, fake_controls);
			expect(pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(pool.retired_voices()[0]).to_equal(v);
		});
		it("retires a part that ends while it runs ahead without placing it", _ {
			Pool pool{CostTable{.mono = 95.f, .poly2 = 120.f, .poly4 = 200.f}};
			pool.set_shared(kShared);
			const auto v = pool.note_on({.note = 60.f, .offset = kBlock + 8}, 1);
			pool.render(kBlock, fake_controls);
			pool.set_fade_samples(8.f);
			pool.fade(v, 20); // its own sample 12: the 8-sample fade ends inside its run ahead
			pool.render(kBlock, fake_controls);
			expect(pool.live_parts()).to_equal(std::size_t{1});
			pool.render(kBlock, fake_controls);
			expect(pool.live_parts()).to_equal(std::size_t{0});
			expect(pool.cost()).to_equal(0.f); // never placed
			expect(pool.retired_voices().size()).to_equal(std::size_t{1});
		});
		it("steals a part waiting to run ahead before it sounds", _ {
			HeapPool heap{1};
			heap.pool.set_shared(kShared);
			const auto first = heap.pool.note_on({.note = 60.f, .offset = kBlock + 8}, 1);
			heap.pool.render(kBlock, fake_controls);
			const auto second = heap.pool.note_on({.note = 70.f}, 2);
			heap.pool.render(kBlock, fake_controls);
			expect(heap.pool.retired_voices().size()).to_equal(std::size_t{1});
			expect(heap.pool.retired_voices()[0]).to_equal(first);
			bool second_live = false;
			heap.pool.for_each_part([&](std::size_t, const Pool::Part& p) { second_live = p.voice == second; });
			expect(second_live).to_equal(true);
		});
		it("mixes parts starting mid-block after its banks, in slot order, each on its sample", _ {
			auto a = std::make_unique<Pool>();
			auto b = std::make_unique<Pool>();
			a->set_shared(kShared);
			b->set_shared(kShared);
			for (uint32_t k = 0; k < 2; ++k) {
				const NoteOn on{.note = 50.f + static_cast<f32>(k)};
				std::ignore = a->note_on(on, k + 1);
				std::ignore = b->note_on(on, k + 1);
			}
			const auto gain = [](const auto& part) { return pool_harness::test_gain(part.on); };
			std::vector<f32> l(kBlock, 0.f);
			std::vector<f32> r(kBlock, 0.f);
			a->render_into(kBlock, fake_controls, gain, l, r);
			b->render(kBlock, fake_controls);
			const std::array<uint32_t, 3> offsets{5, 17, 29};
			for (uint32_t k = 0; k < 3; ++k) {
				const NoteOn on{.note = 60.f + static_cast<f32>(k), .offset = offsets[k]};
				std::ignore = a->note_on(on, k + 3);
				std::ignore = b->note_on(on, k + 3);
			}
			std::ranges::fill(l, 0.f);
			std::ranges::fill(r, 0.f);
			a->render_into(kBlock, fake_controls, gain, l, r);
			b->render(kBlock, fake_controls);
			std::vector<f32> want_l(kBlock, 0.f);
			std::vector<f32> want_r(kBlock, 0.f);
			pool_harness::bank_order_mix(*b, kBlock, want_l, want_r);
			std::size_t entries = 0;
			b->for_each_part([&](std::size_t, const Pool::Part& part) {
				if (part.at.width != Width::None) {
					return;
				}
				++entries;
				pool_harness::Solo<pool_fake::Chain, kBlock> solo{kShared, part.on};
				Pool::Blocks blocks{};
				fake_controls(part, blocks);
				const auto x = solo.block(blocks, kBlock - part.entry);
				const StereoGain g = pool_harness::test_gain(part.on);
				for (std::size_t i = 0; i + part.entry < kBlock; ++i) {
					want_l[part.entry + i] += x[i] * g.left;
					want_r[part.entry + i] += x[i] * g.right;
				}
			});
			expect(entries).to_equal(std::size_t{3});
			std::size_t differ = 0;
			for (std::size_t i = 0; i < kBlock; ++i) {
				differ += (l[i] != want_l[i] || r[i] != want_r[i]) ? 1 : 0;
			}
			expect(differ).to_equal(std::size_t{0});
		});
	});

	context("steppable stages", _ {
		it("knows which stages step and which render only whole blocks", _ {
			expect(steppable_stage<pool_fake::Ramp>).to_equal(true);
			expect(steppable_stage<pool_fake::Gate>).to_equal(true);
			expect(steppable_stage<pool_fake::Countdown>).to_equal(true);
			expect(steppable_stage<pool_harness::BlockOnly<pool_fake::Gate>>).to_equal(false);
			expect(pool_stage<pool_harness::BlockOnly<pool_fake::Gate>>).to_equal(true);
			expect(has_release<pool_harness::BlockOnly<pool_fake::Ramp>>).to_equal(false);
		});
		it("fuses a fully steppable chain, equal to the chain stage by stage", _ {
			const auto d = fused_against<FakePool<Ramp, Gate>, FakePool<BlockOnly<Ramp>, BlockOnly<Gate>>>(kFakeShared,
			                                                                                              kBlock);
			expect(d.compared).to_be_greater_than(std::size_t{1000});
			expect(d.differing).to_equal(std::size_t{0});
			expect(d.pool.layout_differs).to_equal(std::size_t{0});
		});
		it("fuses the steppable rest after a block-only stage", _ {
			const auto d =
			    fused_against<FakePool<BlockOnly<Ramp>, Gate>, FakePool<BlockOnly<Ramp>, BlockOnly<Gate>>>(kFakeShared,
			                                                                                              kBlock);
			expect(d.compared).to_be_greater_than(std::size_t{1000});
			expect(d.differing).to_equal(std::size_t{0});
			expect(d.pool.layout_differs).to_equal(std::size_t{0});
		});
		it("splits a run at any lane's event", _ {
			// Notes 60 to 63 wait 4, 5, 6 and 0 samples: each lane opens at its own sample in one bank.
			const auto d = fused_against<FakePool<Ramp, Countdown, Gate>,
			                             FakePool<BlockOnly<Ramp>, BlockOnly<Countdown>, BlockOnly<Gate>>>(
			    kCountdownShared, kBlock);
			expect(d.compared).to_be_greater_than(std::size_t{1000});
			expect(d.differing).to_equal(std::size_t{0});
			expect(d.pool.layout_differs).to_equal(std::size_t{0});
		});
		it("renders short blocks the same", _ {
			const auto d = fused_against<FakePool<Ramp, Countdown, Gate>,
			                             FakePool<BlockOnly<Ramp>, BlockOnly<Countdown>, BlockOnly<Gate>>>(
			    kCountdownShared, 5, 30);
			expect(d.compared).to_be_greater_than(std::size_t{200});
			expect(d.differing).to_equal(std::size_t{0});
			expect(d.pool.layout_differs).to_equal(std::size_t{0});
		});
		it("matches each part alone with a lane event in the chain", _ {
			pool_harness::Harness<FakePool<Ramp, Countdown, Gate>, kBlock> h{kCountdownShared,
			                                                                  any_controls<FakePool<Ramp, Countdown, Gate>::Part,
			                                                                               FakePool<Ramp, Countdown, Gate>::Blocks>};
			for (uint32_t k = 0; k < 6; ++k) {
				std::ignore = h.pool.note_on({.note = 60.f + static_cast<f32>(k)}, k + 1);
			}
			for (int b = 0; b < 4; ++b) {
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{500});
			expect(h.mismatches).to_equal(std::size_t{0});
		});
		it("places the tail where the steppable stages begin", _ {
			expect(FakePool<Ramp, Gate>::kFusedFrom).to_equal(std::size_t{0});
			expect(FakePool<BlockOnly<Ramp>, Gate>::kFusedFrom).to_equal(std::size_t{1});
			expect(FakePool<BlockOnly<Ramp>, BlockOnly<Gate>>::kFusedFrom).to_equal(std::size_t{2});
			expect(FakePool<Ramp, BlockOnly<Gate>>::kFusedFrom).to_equal(std::size_t{2});
		});
	});
});
// clang-format on
DELUGE_SPEC(voice_pool_spec, voice_pool_spec_body)
