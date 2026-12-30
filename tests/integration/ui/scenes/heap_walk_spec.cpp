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
// The MEM_GUARD heap walk (GeneralMemoryAllocator::checkEverythingOk) against allocations on another thread: the walk
// reads every block header, so it must exclude every other context's heap step while it reads them.

#include "memory/general_memory_allocator.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

#include "cppspec.hpp"

import deluge.base.contract;

namespace {

/// Allocates and frees on its own thread until stopped: blocks of on-chip and external sizes, so both heaps split and
/// merge headers while the walk reads them.
class Churn {
public:
	Churn()
	    : thread_{[this](const std::stop_token& stop) {
		      constexpr std::array<uint32_t, 6> kSizes{24, 200, 1'500, 9'000, 40'000, 300'000};
		      std::array<void*, 32> held{};
		      for (uint32_t i = 0; !stop.stop_requested(); ++i) {
			      void*& slot = held[i % held.size()];
			      if (slot != nullptr) {
				      GeneralMemoryAllocator::get().dealloc(slot);
			      }
			      slot = GeneralMemoryAllocator::get().alloc(kSizes[(i * 7) % kSizes.size()]);
			      steps_.fetch_add(1, std::memory_order_relaxed);
		      }
		      for (void* each : held) {
			      GeneralMemoryAllocator::get().dealloc(each);
		      }
	      }} {}

	/// Waits until the thread has made @p count heap steps, so the walks below overlap its churn.
	void waitFor(uint32_t count) const {
		while (steps_.load(std::memory_order_relaxed) < count) {
			std::this_thread::yield();
		}
	}

private:
	std::atomic<uint32_t> steps_{0};
	std::jthread thread_;
};

} // namespace

// clang-format off
describe heap_walk("the MEM_GUARD heap walk", ${
	it("finds both heaps intact while another thread allocates and frees", _ {
		uint32_t violations = 0;
		{
			const Churn churn;
			churn.waitFor(1'000);
			for (int walk = 0; walk < 2'000; ++walk) {
				try {
					const deluge::contract::ExpectViolation scope;
					GeneralMemoryAllocator::get().checkEverythingOk("heap_walk_spec");
				} catch (const deluge::contract::Violation&) {
					++violations;
				}
			}
		}
		expect(violations).to_equal(0u);
	});
});
// clang-format on

CPPSPEC_SPEC(heap_walk)
