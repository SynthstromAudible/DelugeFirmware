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

// host::HostMemory over the test platform: the plugin memory service's render tier. Reservations apply each in their
// own section; the render takes and gives against them; block pools are shared by size and alignment, their first
// chunks on-chip and the rest spilled, topped up and trimmed by the job.

#include "host/memory/host_memory.h"
#include "host/memory/render_arena.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"
#include "support/memory/test_platform.h"

#include <cppspec.hpp>

import std;

using deluge::host::HostMemory;
using deluge::plugin::BlockPoolId;
using deluge::plugin::Placement;
using deluge::plugin::Reservation;
using deluge::test::TestPlatform;

namespace {

/// The live inputs' shifter block on the device.
constexpr std::size_t kShifterBytes = 304;

/// @return Every free block of @p pool, taken.
std::vector<void*> drain(HostMemory& memory, BlockPoolId pool) {
	std::vector<void*> blocks;
	while (void* block = memory.take(pool)) {
		blocks.push_back(block);
	}
	return blocks;
}

} // namespace

// clang-format off
describe host_memory("the host's memory service", ${
	context("reservations", _ {
		it("applies reserve, resize and release each in one section of its own", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const std::size_t before = platform.sections();
			const Reservation r = memory.reserve(4096);
			expect(static_cast<bool>(r)).to_be_true();
			expect(platform.sections()).to_equal(before + 1);
			memory.resize(r, 8192);
			expect(platform.sections()).to_equal(before + 2);
			memory.release(r);
			expect(platform.sections()).to_equal(before + 3);
			expect(platform.nested_sections()).to_equal(std::size_t{0});
		});

		it("lends a region for the first reservation and returns it at the last release", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const Reservation r = memory.reserve(4096);
			expect(memory.stats().regions).to_equal(std::uint32_t{1});
			expect(memory.stats().reservations).to_equal(std::uint32_t{1});
			memory.release(r);
			expect(memory.stats().regions).to_equal(std::uint32_t{0});
			expect(platform.live_at(Placement::Large)).to_equal(std::size_t{0});
		});

		it("takes aligned blocks against a reservation and takes them back", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const Reservation r = memory.reserve(4096);
			void* block = memory.take(r, 4096);
			expect(block).not_().to_be_null();
			expect(reinterpret_cast<std::uintptr_t>(block) % 16).to_equal(std::uintptr_t{0});
			expect(memory.arena().live_blocks()).to_equal(std::size_t{1});
			memory.give(r, block, 4096);
			expect(memory.arena().live_blocks()).to_equal(std::size_t{0});
			memory.release(r);
		});

		it("counts a take against no reservation as a shortfall", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			expect(memory.take(Reservation{}, 4096)).to_be_null();
			expect(memory.stats().shortfalls).to_equal(std::uint32_t{1});
		});

		it("raises a reservation that a take outgrows", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const Reservation r = memory.reserve(1024);
			void* block = memory.take(r, 65536);
			expect(memory.arena().reserve(0)).to_equal(std::size_t{65536});
			memory.give(r, block, 65536);
			memory.release(r);
		});

		it("lends the regions a load's reservations need when the job runs", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			std::vector<Reservation> held;
			for (int i = 0; i < 5; i++) {
				held.push_back(memory.reserve(HostMemory::kTapeArena.largest_bytes));
			}
			memory.maintain();
			expect(memory.arena().margin_holds()).to_be_true();
			expect(memory.stats().runs).to_equal(std::uint32_t{1});
			for (Reservation r : held) {
				memory.release(r);
			}
		});

		it("refuses a reservation when the platform has no memory for it", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			platform.refuse_from(0);
			expect(static_cast<bool>(memory.reserve(4096))).to_be_false();
		});
	});

	context("block pools", _ {
		it("gives one pool per size and alignment", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const BlockPoolId a = memory.pool(kShifterBytes, 16);
			expect(static_cast<bool>(a)).to_be_true();
			expect(memory.pool(kShifterBytes, 16).id).to_equal(a.id);
			expect(memory.pool(kShifterBytes, 8).id).not_().to_equal(a.id);
			expect(memory.pool(512, 16).id).not_().to_equal(a.id);
		});

		it("carves its first chunks from on-chip memory", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			(void)memory.pool(kShifterBytes, 16);
			expect(platform.live_at(Placement::Render)).to_equal(std::size_t{1});
			expect(memory.stats().chunks_spilled).to_equal(std::uint32_t{0});
		});

		it("spills a chunk to SDRAM when on-chip memory is spent, and counts it", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			platform.refuse_render(true);
			const BlockPoolId p = memory.pool(kShifterBytes, 16);
			expect(platform.live_at(Placement::Large)).to_equal(std::size_t{1});
			expect(memory.stats().chunks_spilled).to_equal(std::uint32_t{1});
			void* block = memory.take(p);
			expect(block).not_().to_be_null();
			memory.give(p, block);
		});

		it("hands out aligned blocks of its size", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const BlockPoolId p = memory.pool(kShifterBytes, 16);
			const std::vector<void*> blocks = drain(memory, p);
			expect(blocks.size()).to_equal(HostMemory::kPoolChunkBlocks);
			for (std::size_t i = 0; i < blocks.size(); i++) {
				expect(reinterpret_cast<std::uintptr_t>(blocks[i]) % 16).to_equal(std::uintptr_t{0});
			}
			for (void* block : blocks) {
				memory.give(p, block);
			}
		});

		it("wakes the job below its low water, and the job tops it up", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const BlockPoolId p = memory.pool(kShifterBytes, 16);
			const std::size_t wakes = platform.wakes();
			std::vector<void*> held;
			for (std::size_t i = 0; i <= HostMemory::kPoolChunkBlocks - HostMemory::kPoolLowWater; i++) {
				held.push_back(memory.take(p));
			}
			expect(platform.wakes()).to_be_greater_than(wakes);
			memory.maintain();
			expect(platform.live_at(Placement::Render)).to_equal(std::size_t{2});
			for (void* block : held) {
				memory.give(p, block);
			}
		});

		it("refuses when empty, and counts the refusal", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const BlockPoolId p = memory.pool(kShifterBytes, 16);
			const std::vector<void*> blocks = drain(memory, p);
			expect(memory.take(p)).to_be_null();
			expect(memory.stats().pool_refusals).to_equal(std::uint32_t{2}); // drain's last take, and this one
			for (void* block : blocks) {
				memory.give(p, block);
			}
		});

		it("gives back surplus chunks once their blocks are back, spilled first", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const BlockPoolId p = memory.pool(kShifterBytes, 16);
			std::vector<void*> held;
			for (int round = 0; round < 3; round++) { // render chunks, then a spilled one past the quota
				for (void* block : drain(memory, p)) {
					held.push_back(block);
				}
				memory.maintain();
			}
			platform.refuse_render(true);
			for (void* block : drain(memory, p)) {
				held.push_back(block);
			}
			memory.maintain();
			expect(platform.live_at(Placement::Large)).to_equal(std::size_t{1});
			for (void* block : held) {
				memory.give(p, block);
			}
			for (int i = 0; i < 8; i++) {
				memory.maintain();
			}
			expect(platform.live_at(Placement::Large)).to_equal(std::size_t{0});
			expect(platform.live_at(Placement::Render)).to_equal(std::size_t{1});
		});

		it("wakes the job when gives leave a chunk's worth spare, and the job gives every surplus chunk back", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			const BlockPoolId p = memory.pool(kShifterBytes, 16);
			std::vector<void*> held;
			for (int round = 0; round < 3; round++) {
				for (void* block : drain(memory, p)) {
					held.push_back(block);
				}
				memory.maintain();
			}
			for (void* block : drain(memory, p)) {
				held.push_back(block);
			}
			expect(platform.live_at(Placement::Render)).to_equal(std::size_t{4});
			const std::size_t wakes = platform.wakes();
			for (void* block : held) {
				memory.give(p, block);
			}
			expect(platform.wakes()).to_equal(wakes + 1);
			memory.maintain();
			expect(platform.live_at(Placement::Render)).to_equal(std::size_t{1});
		});

		it("holds at most kMaxPools pools", _ {
			TestPlatform platform;
			HostMemory memory{platform};
			for (std::size_t i = 0; i < HostMemory::kMaxPools; i++) {
				expect(static_cast<bool>(memory.pool(64 * (i + 1), 16))).to_be_true();
			}
			expect(static_cast<bool>(memory.pool(4096, 16))).to_be_false();
		});
	});

	it("passes allocate and free through to the platform", _ {
		TestPlatform platform;
		HostMemory memory{platform};
		void* block = memory.allocate(256, 32, Placement::Fast);
		expect(platform.live_at(Placement::Fast)).to_equal(std::size_t{1});
		memory.free(block);
		expect(platform.live_at(Placement::Fast)).to_equal(std::size_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(host_memory)
