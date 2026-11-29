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

#include "dsp/core/flush_to_zero.h"
#include "synth/pool/stage.h"
#include "synth/pool/voice_pool.h"

#include "pool_fake_chain.h"

#include <array>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::synth::fp;

static_assert(pool_stage<pool_fake::Ramp>);
static_assert(pool_stage<pool_fake::Gate>);
static_assert(!has_finished<pool_fake::Ramp>);
static_assert(has_release<pool_fake::Gate> && has_fade<pool_fake::Gate> && has_finished<pool_fake::Gate>);

namespace {

using Pool = VoicePool<pool_fake::Chain, 16, 32>;
using deluge::dsp::f32;
constexpr std::size_t kBlock = 32;

/// The controls every part gets: its step from its note, its gain from its unison part.
void controls(const Pool::Part& part, Pool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks).step = part.on.note * 0.001f;
	std::get<1>(blocks).gain = 1.f + (static_cast<f32>(part.on.unison_part) * 0.25f);
}

/// One part rendered alone through the chain in Mono: the reference a pooled part must equal bit for bit.
class Solo {
public:
	Solo(const Pool::Shared& shared, const Pool::Part& part) : shared_{shared}, part_{part} {
		using pool_fake::Gate;
		using pool_fake::Ramp;
		rc_ = Ramp::coefficients(std::get<0>(shared_), part.on);
		rs_ = Ramp::start(std::get<0>(shared_), part.on);
		gc_ = Gate::coefficients(std::get<1>(shared_), part.on);
		gs_ = Gate::start(std::get<1>(shared_), part.on);
	}
	void release() { pool_fake::Gate::release(std::get<1>(shared_), gs_); }
	void fade() { pool_fake::Gate::fade(std::get<1>(shared_), gs_); }
	[[nodiscard]] std::array<f32, kBlock> block() {
		Pool::Blocks blocks{};
		controls(part_, blocks);
		std::array<f32, kBlock> io{};
		pool_fake::Ramp::render_block(std::get<0>(shared_), rc_, std::get<0>(blocks), rs_, std::span<f32>{io});
		pool_fake::Gate::render_block(std::get<1>(shared_), gc_, std::get<1>(blocks), gs_, std::span<f32>{io});
		return io;
	}

private:
	Pool::Shared shared_;
	Pool::Part part_;
	pool_fake::Ramp::CoefficientsT<f32> rc_{};
	pool_fake::Ramp::StateT<f32> rs_{};
	pool_fake::Gate::CoefficientsT<f32> gc_{};
	pool_fake::Gate::StateT<f32> gs_{};
};

/// Runs a pool and a Solo per part side by side: each block, every live part's output must equal its Solo's.
struct Harness {
	Pool pool;
	Pool::Shared shared{pool_fake::Ramp::Shared{.scale = 0.5f},
	                    pool_fake::Gate::Shared{.release_samples = 40.f, .fade_samples = 8.f}};
	std::map<std::pair<Pool::VoiceId, uint32_t>, Solo> solos;
	std::size_t mismatches = 0;
	std::size_t compared = 0;

	std::set<std::pair<Pool::VoiceId, uint32_t>> faded;

	Harness() { pool.set_shared(shared); }

	void release(Pool::VoiceId voice) {
		pool.release(voice);
		for (auto& [key, solo] : solos) {
			if (key.first == voice) {
				solo.release();
			}
		}
	}
	/// Fades the Solos of the voices the pool marked leaving since the last block.
	void follow_steals() {
		pool.for_each_part([&](std::size_t /*slot*/, const Pool::Part& part) {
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
		pool.for_each_part([&](std::size_t slot, const Pool::Part& part) {
			const auto key = std::pair{part.voice, part.on.unison_part};
			auto entry = solos.try_emplace(key, shared, part).first;
			const std::array<f32, kBlock> want = entry->second.block();
			for (std::size_t i = 0; i < kBlock; ++i) {
				++compared;
				if (pool.output(slot, i) != want[i]) {
					++mismatches;
				}
			}
		});
	}
};

} // namespace

// clang-format off
describe voice_pool_spec_body("float voice pool", ${
	deluge::dsp::fp::FlushToZero ftz;
	context("the fake chain", _ {
		it("ramps, gates on velocity and releases to silence", _ {
			using pool_fake::Gate;
			using pool_fake::Ramp;
			const Ramp::Shared ramp_shared{};
			const Gate::Shared gate_shared{.release_samples = 3.f, .fade_samples = 2.f};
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
			Gate::release(gate_shared, gs);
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
		it("steals the oldest released voice first, fades it one block and admits the new note after", _ {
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
			h.block(); // voice 5 fades over this block; the new note waits
			bool late_live = false;
			h.pool.for_each_part([&](std::size_t, const Pool::Part& p) { if (p.voice == late) { late_live = true; } });
			expect(late_live).to_equal(false);
			h.block(); // voice 5 retired, the new note admitted at this edge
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
	context("cost", _ {
		it("reports the banks it renders and the change a part more or fewer makes", _ {
			Pool pool{CostTable{.mono = 95.f, .poly2 = 120.f, .poly4 = 200.f}};
			pool.set_shared({});
			std::ignore = pool.note_on({.note = 60.f}, 1);
			pool.render(kBlock, controls);
			expect(pool.cost()).to_equal(95.f);
			expect(pool.marginal_cost(1)).to_equal(25.f);  // Mono → Poly2
			expect(pool.marginal_cost(3)).to_equal(105.f); // Mono → Poly4
			expect(pool.saving(1)).to_equal(95.f);
			std::ignore = pool.note_on({.note = 62.f}, 2);
			std::ignore = pool.note_on({.note = 64.f}, 3);
			std::ignore = pool.note_on({.note = 65.f}, 4);
			std::ignore = pool.note_on({.note = 67.f}, 5);
			pool.render(kBlock, controls);
			expect(pool.cost()).to_equal(295.f);         // Poly4 + Mono
			expect(pool.saving(1)).to_equal(95.f);        // → Poly4
			expect(pool.marginal_cost(1)).to_equal(25.f); // → Poly4 + Poly2
		});
	});
});
// clang-format on
DELUGE_SPEC(voice_pool_spec, voice_pool_spec_body)
