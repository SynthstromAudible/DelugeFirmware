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

#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

import std;

namespace deluge::test {

/// @brief A plugin memory over the C++ heap that counts what is live and refuses from a chosen allocation on.
class CountingMemory final : public plugin::MemoryService {
public:
	CountingMemory() = default;
	~CountingMemory() override {
		for (const auto& [block, align] : blocks_) {
			::operator delete(block, std::align_val_t{align});
		}
	}
	CountingMemory(const CountingMemory&) = delete;
	CountingMemory& operator=(const CountingMemory&) = delete;
	CountingMemory(CountingMemory&&) = delete;
	CountingMemory& operator=(CountingMemory&&) = delete;

	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement /*where*/) override {
		if (allocations_++ >= refuse_from_) {
			return nullptr;
		}
		void* block = ::operator new(bytes, std::align_val_t{align});
		blocks_.emplace(block, align);
		return block;
	}
	void free(void* p) override {
		if (p == nullptr) {
			return;
		}
		const auto it = blocks_.find(p);
		if (it == blocks_.end()) {
			++stray_frees_;
			return;
		}
		::operator delete(p, std::align_val_t{it->second});
		blocks_.erase(it);
	}

	/// @brief Allocations from the @p n-th (counted from 0) on return null.
	void refuse_from(std::size_t n) { refuse_from_ = n; }
	/// @return Blocks given and not yet freed.
	[[nodiscard]] std::size_t live() const { return blocks_.size(); }
	/// @return Allocations asked for, refused ones included.
	[[nodiscard]] std::size_t allocations() const { return allocations_; }
	/// @return Frees of a block this memory did not give.
	[[nodiscard]] std::size_t stray_frees() const { return stray_frees_; }

private:
	std::map<void*, std::size_t> blocks_;
	std::size_t allocations_ = 0;
	std::size_t stray_frees_ = 0;
	std::size_t refuse_from_ = std::numeric_limits<std::size_t>::max();
};

} // namespace deluge::test
