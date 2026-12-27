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

// host::RenderArena over the test platform: regions lent from the C++ heap, each a first-fit heap, with counts of the
// allocations, sections and wakes. The arena lends when its margin is short, takes blocks from its regions, returns
// the regions it no longer needs as slots close, counts a take that finds no room, and allocates nothing inside the
// section.

#include "host/memory/render_arena.h"
#include "plugin/types/placement.h"
#include "support/memory/test_platform.h"

#include "support/matchers/contract_matchers.h"
#include <cppspec.hpp>

import std;

using deluge::host::ArenaChange;
using deluge::host::RenderArena;
using deluge::test::TestPlatform;
using deluge::test::matchers::calling;
using Intent = RenderArena::Intent;

namespace {

/// The delays' shape: 1.5 MB regions, the largest tape (88,220 frames of 8 bytes), room for two of them.
constexpr RenderArena::Shape kTape{.region_bytes = std::size_t{1536} * 1024,
                                   .largest_bytes = std::size_t{88200 + 20} * 8,
                                   .headroom_blocks = 2,
                                   .block_overhead = 64};
/// A tape at the neutral rate: 16,404 frames.
constexpr std::size_t kNeutral = std::size_t{16384 + 20} * 8;
/// A reserve of 550,000 bytes: a region holds two, not three.
constexpr std::size_t kTwoPerRegion = 550000;
/// A small shape, for blocks of any size.
constexpr RenderArena::Shape kSmall{
    .region_bytes = 4096, .largest_bytes = 1024, .headroom_blocks = 1, .block_overhead = 16};

/// @brief Runs one owner's change as the host's memory does: room for @p slots slots and the lend before the section,
/// @p body and the commit inside it, the returns after.
void change(TestPlatform& platform, RenderArena& arena, Intent intent, const std::function<void()>& body,
            std::size_t slots = 1) {
	(void)arena.prepare_capacity(slots);
	ArenaChange step = arena.prepare(intent);
	platform.exclude_render([&] {
		body();
		arena.commit(step);
	});
	arena.finish(step);
}

/// @return A slot opened for @p bytes in its own change.
std::size_t open(TestPlatform& platform, RenderArena& arena, std::size_t bytes) {
	std::size_t slot = 0;
	change(platform, arena, Intent::Opening, [&] { slot = arena.open_slot(bytes); });
	return slot;
}

/// Closes @p slot in its own change.
void close(TestPlatform& platform, RenderArena& arena, std::size_t slot) {
	change(platform, arena, Intent::Closing, [&] { arena.close_slot(slot); });
}

/// Runs the job's maintenance once.
void maintain(TestPlatform& platform, RenderArena& arena) {
	change(platform, arena, Intent::Keeping, [] {});
}

/// Maintains @p arena until it lends nothing more, as the job does on each wake.
void settle(TestPlatform& platform, RenderArena& arena) {
	for (int i = 0; i < 8; i++) {
		maintain(platform, arena);
	}
}

} // namespace

// clang-format off
describe render_arena("the host's render arena", ${
	it("lends a region when its first slot opens, and holds the margin", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		expect(arena.regions()).to_equal(std::size_t{0});
		const std::size_t slot = open(platform, arena, kNeutral);
		expect(arena.regions()).to_equal(std::size_t{1});
		expect(arena.open_slots()).to_equal(std::size_t{1});
		expect(arena.holds_margin()).to_be_true();
		expect(platform.live_at(deluge::plugin::Placement::Large)).to_equal(std::size_t{1});
		close(platform, arena, slot);
	});
	it("takes blocks until a region is full, counts the take that finds no room, and wakes the job", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t slot = open(platform, arena, 16);
		void* a = arena.take(kTape.largest_bytes);
		void* b = arena.take(kTape.largest_bytes);
		expect(a).not_().to_be_null();
		expect(b).not_().to_be_null();
		expect(arena.take(kTape.largest_bytes)).to_be_null();
		expect(arena.shortfalls()).to_equal(std::uint32_t{1});
		expect(platform.wakes()).to_equal(std::size_t{3});
		expect(arena.live_blocks()).to_equal(std::size_t{2});
		arena.give_back(a, kTape.largest_bytes);
		arena.give_back(b, kTape.largest_bytes);
		close(platform, arena, slot);
	});
	it("lends another region once its blocks have used the margin", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t slot = open(platform, arena, 16);
		void* a = arena.take(kTape.largest_bytes);
		void* b = arena.take(kTape.largest_bytes);
		maintain(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{2});
		expect(arena.holds_margin()).to_be_true();
		void* c = arena.take(kTape.largest_bytes);
		expect(c).not_().to_be_null();
		expect(arena.live_blocks()).to_equal(std::size_t{3});
		for (void* block : {a, b, c}) {
			arena.give_back(block, kTape.largest_bytes);
		}
		close(platform, arena, slot);
	});
	it("keeps a region its blocks left empty while its slot stays open", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t slot = open(platform, arena, 16);
		void* a = arena.take(kTape.largest_bytes);
		void* b = arena.take(kTape.largest_bytes);
		maintain(platform, arena);
		arena.give_back(a, kTape.largest_bytes);
		arena.give_back(b, kTape.largest_bytes);
		maintain(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{2});
		expect(platform.live_at(deluge::plugin::Placement::Large)).to_equal(std::size_t{2});
		close(platform, arena, slot);
	});
	it("lends nothing for a take that leaves the margin held", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		std::array<std::size_t, 2> slots{};
		change(platform, arena, Intent::Opening, [&] {
			for (std::size_t& slot : slots) {
				slot = arena.open_slot(kNeutral);
			}
		}, 2);
		maintain(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{2});
		const std::size_t allocations = platform.allocations();
		void* block = arena.take(16);
		maintain(platform, arena);
		expect(platform.allocations()).to_equal(allocations);
		arena.give_back(block, 16);
		for (std::size_t slot : slots) {
			close(platform, arena, slot);
		}
	});
	it("returns the regions that closing slots leave spare", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		std::array<std::size_t, 12> slots{};
		change(platform, arena, Intent::Opening, [&] {
			for (std::size_t& slot : slots) {
				slot = arena.open_slot(kNeutral);
			}
		}, slots.size());
		maintain(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{2});
		change(platform, arena, Intent::Closing, [&] {
			for (std::size_t slot : std::span{slots}.first(11)) {
				arena.close_slot(slot);
			}
		});
		expect(arena.regions()).to_equal(std::size_t{1});
		expect(platform.live_at(deluge::plugin::Placement::Large)).to_equal(std::size_t{1});
		close(platform, arena, slots.back());
	});
	it("lends nothing to close a slot", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t slot = open(platform, arena, 16);
		void* block = arena.take(kTape.largest_bytes);
		const std::size_t allocations = platform.allocations();
		arena.give_back(block, kTape.largest_bytes);
		close(platform, arena, slot);
		expect(platform.allocations()).to_equal(allocations);
		expect(arena.regions()).to_equal(std::size_t{0});
	});
	it("returns every region once no slot is open", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		close(platform, arena, open(platform, arena, kNeutral));
		expect(arena.regions()).to_equal(std::size_t{0});
		expect(platform.live_at(deluge::plugin::Placement::Large)).to_equal(std::size_t{0});
	});
	it("holds room for each open slot's reserve", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		std::array<std::size_t, 12> slots{};
		change(platform, arena, Intent::Opening, [&] {
			for (std::size_t& slot : slots) {
				slot = arena.open_slot(kNeutral);
			}
		}, slots.size());
		expect(arena.regions()).to_equal(std::size_t{1});
		expect(arena.holds_margin()).to_be_false();
		maintain(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{2});
		expect(arena.holds_margin()).to_be_true();
		change(platform, arena, Intent::Closing, [&] {
			for (std::size_t slot : slots) {
				arena.close_slot(slot);
			}
		});
	});
	it("keeps a slot open whose region could not be lent, and lends at the next maintenance", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		expect(arena.prepare_capacity(1)).to_be_true();
		platform.refuse_from(platform.allocations());
		ArenaChange step = arena.prepare(Intent::Opening);
		std::size_t slot = 0;
		platform.exclude_render([&] {
			slot = arena.open_slot(kNeutral);
			arena.commit(step);
		});
		arena.finish(step);
		platform.refuse_from(std::numeric_limits<std::size_t>::max());
		expect(arena.regions()).to_equal(std::size_t{0});
		expect(arena.open_slots()).to_equal(std::size_t{1});
		expect(arena.take(16)).to_be_null();
		maintain(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{1});
		close(platform, arena, slot);
	});
	it("lends nothing while the margin holds", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t first = open(platform, arena, kNeutral);
		maintain(platform, arena);
		const std::size_t second = open(platform, arena, 16);
		expect(platform.live_at(deluge::plugin::Placement::Large)).to_equal(std::size_t{1});
		close(platform, arena, first);
		close(platform, arena, second);
	});
	it("places five slots' largest reserves before any of their blocks is taken", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		std::array<std::size_t, 5> slots{};
		for (std::size_t& slot : slots) {
			slot = open(platform, arena, kTape.largest_bytes);
		}
		settle(platform, arena);
		expect(arena.holds_margin()).to_be_true();
		std::array<void*, 5> blocks{};
		for (void*& block : blocks) {
			block = arena.take(kTape.largest_bytes);
		}
		expect(arena.shortfalls()).to_equal(std::uint32_t{0});
		for (void* block : blocks) {
			arena.give_back(block, kTape.largest_bytes);
		}
		for (std::size_t slot : slots) {
			close(platform, arena, slot);
		}
	});
	it("packs reserves into regions where a byte count would find room that is not there", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		std::array<std::size_t, 3> slots{};
		for (std::size_t& slot : slots) {
			slot = open(platform, arena, kTwoPerRegion);
		}
		settle(platform, arena);
		expect(arena.regions()).to_equal(std::size_t{3});
		for (std::size_t slot : slots) {
			close(platform, arena, slot);
		}
	});
	it("wakes the job when the render raises a reserve past the margin", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t slot = open(platform, arena, kNeutral);
		settle(platform, arena);
		const std::size_t before = platform.wakes();
		arena.raise_reserve(slot, kTape.largest_bytes);
		expect(platform.wakes()).to_be_greater_than(before);
		expect(arena.holds_margin()).to_be_false();
		settle(platform, arena);
		expect(arena.holds_margin()).to_be_true();
		close(platform, arena, slot);
	});
	it("reuses a closed slot", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t first = open(platform, arena, 16);
		const std::size_t second = open(platform, arena, 16);
		close(platform, arena, first);
		expect(open(platform, arena, 16)).to_equal(first);
		close(platform, arena, first);
		close(platform, arena, second);
	});
	it("opens a slot inside the section without allocating", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		expect(arena.prepare_capacity(1)).to_be_true();
		const std::size_t before = platform.allocations();
		std::size_t slot = 0;
		platform.exclude_render([&] { slot = arena.open_slot(kTape.largest_bytes); });
		expect(platform.allocations()).to_equal(before);
		expect(arena.holds_margin()).to_be_false();
		close(platform, arena, slot);
	});
	it("grows its slots past the first table without allocating inside the section", _ {
		TestPlatform platform;
		RenderArena arena{platform, kSmall};
		std::vector<std::size_t> slots;
		for (int i = 0; i < 40; i++) {
			expect(arena.prepare_capacity(1)).to_be_true();
			const std::size_t before = platform.allocations();
			platform.exclude_render([&] { slots.push_back(arena.open_slot(8)); });
			expect(platform.allocations()).to_equal(before);
		}
		for (std::size_t i = 0; i < slots.size(); i++) {
			expect(arena.reserve(slots[i])).to_equal(std::size_t{8});
		}
		change(platform, arena, Intent::Closing, [&] {
			for (std::size_t slot : slots) {
				arena.close_slot(slot);
			}
		});
	});
	it("takes bytes, not tapes", _ {
		TestPlatform platform;
		RenderArena arena{platform, kSmall};
		const std::size_t slot = open(platform, arena, 256);
		void* a = arena.take(100);
		void* b = arena.take(300);
		expect(a).not_().to_be_null();
		expect(b).not_().to_be_null();
		arena.give_back(a, 100);
		arena.give_back(b, 300);
		close(platform, arena, slot);
	});
	it("violates on closing a slot that is not open", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		to_violate_contract(expect(calling([&] { arena.close_slot(0); })), "RA01");
	});
	it("violates on giving back a block it never handed out", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		const std::size_t slot = open(platform, arena, 16);
		std::array<std::byte, 64> foreign{};
		to_violate_contract(expect(calling([&] { arena.give_back(foreign.data(), foreign.size()); })), "RA02");
		close(platform, arena, slot);
	});
	it("violates on opening a slot with no room made for it", _ {
		TestPlatform platform;
		RenderArena arena{platform, kTape};
		to_violate_contract(expect(calling([&] { (void)arena.open_slot(16); })), "RA03");
	});
});
// clang-format on

CPPSPEC_SPEC(render_arena)
