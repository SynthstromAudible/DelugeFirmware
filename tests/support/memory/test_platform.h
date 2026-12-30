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

#include "base/function_ref.h"
#include "host/memory/platform.h"
#include "plugin/types/placement.h"

import std;

namespace deluge::test {

/// @brief The host's platform over the C++ heap, for specs: it counts what is live, refuses from a chosen allocation
/// on, records each block's placement, builds first-fit heaps over lent regions, and counts its sections and wakes.
class TestPlatform final : public host::Platform {
public:
	TestPlatform() = default;
	~TestPlatform() override {
		for (const auto& [block, info] : blocks_) {
			::operator delete(block, std::align_val_t{info.align});
		}
	}
	TestPlatform(const TestPlatform&) = delete;
	TestPlatform& operator=(const TestPlatform&) = delete;
	TestPlatform(TestPlatform&&) = delete;
	TestPlatform& operator=(TestPlatform&&) = delete;

	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) override {
		if (allocations_++ >= refuse_from_ || (where == plugin::Placement::Render && refuse_render_)) {
			return nullptr;
		}
		void* block = ::operator new(bytes, std::align_val_t{align});
		blocks_.emplace(block, Block{.align = align, .where = where});
		return block;
	}
	void free(void* block) override {
		if (block == nullptr) {
			return;
		}
		const auto found = blocks_.find(block);
		if (found == blocks_.end()) {
			++stray_frees_;
			return;
		}
		std::erase_if(heaps_, [&](const std::unique_ptr<Heap>& heap) { return heap->base == block; });
		::operator delete(block, std::align_val_t{found->second.align});
		blocks_.erase(found);
	}
	[[nodiscard]] void* create_heap(void* region, std::size_t bytes) override {
		heaps_.push_back(std::make_unique<Heap>(Heap{.base = static_cast<std::byte*>(region), .size = bytes}));
		return heaps_.back().get();
	}
	[[nodiscard]] void* heap_alloc(void* heap, std::size_t bytes) override {
		return static_cast<Heap*>(heap)->alloc(bytes);
	}
	void heap_free(void* heap, void* block) override { static_cast<Heap*>(heap)->free(block); }
	void exclude_render(base::function_ref<void()> body) override {
		if (excluding_) {
			++nested_sections_;
		}
		excluding_ = true;
		++sections_;
		body();
		excluding_ = false;
	}
	void wake() override { ++wakes_; }

	/// @brief Allocations from the @p n-th (counted from 0) on return null.
	void refuse_from(std::size_t n) { refuse_from_ = n; }
	/// @brief Whether Placement::Render allocations return null, as on a device whose on-chip memory is spent.
	void refuse_render(bool refuse) { refuse_render_ = refuse; }
	/// @return Blocks given and not yet freed.
	[[nodiscard]] std::size_t live() const { return blocks_.size(); }
	/// @return Allocations asked for, refused ones included.
	[[nodiscard]] std::size_t allocations() const { return allocations_; }
	/// @return Frees of a block this platform did not give.
	[[nodiscard]] std::size_t stray_frees() const { return stray_frees_; }
	/// @return How many live blocks were asked for at @p where.
	[[nodiscard]] std::size_t live_at(plugin::Placement where) const {
		return static_cast<std::size_t>(
		    std::ranges::count(blocks_ | std::views::values | std::views::transform(&Block::where), where));
	}
	/// @return Sections run.
	[[nodiscard]] std::size_t sections() const { return sections_; }
	/// @return Sections entered from inside another.
	[[nodiscard]] std::size_t nested_sections() const { return nested_sections_; }
	/// @return Whether a section is running.
	[[nodiscard]] bool excluding() const { return excluding_; }
	/// @return Wakes asked for.
	[[nodiscard]] std::size_t wakes() const { return wakes_; }

private:
	struct Block {
		std::size_t align;
		plugin::Placement where;
	};
	/// A first-fit heap over one lent region, 16-byte aligned.
	struct Heap {
		std::byte* base = nullptr;
		std::size_t size = 0;
		std::vector<std::pair<std::size_t, std::size_t>> blocks; ///< (offset, size), sorted by offset

		void* alloc(std::size_t bytes) {
			const std::size_t need = (bytes + 15) & ~std::size_t{15};
			std::size_t at = 0;
			for (auto next = blocks.begin();; ++next) {
				const std::size_t end = next == blocks.end() ? size : next->first;
				if (end >= at && end - at >= need) {
					blocks.insert(next, {at, need});
					return base + at;
				}
				if (next == blocks.end()) {
					return nullptr;
				}
				at = next->first + next->second;
			}
		}
		void free(void* block) {
			const auto offset = static_cast<std::size_t>(static_cast<std::byte*>(block) - base);
			std::erase_if(blocks, [&](const auto& b) { return b.first == offset; });
		}
	};

	std::map<void*, Block> blocks_;
	std::vector<std::unique_ptr<Heap>> heaps_;
	std::size_t allocations_ = 0;
	std::size_t stray_frees_ = 0;
	std::size_t refuse_from_ = std::numeric_limits<std::size_t>::max();
	bool refuse_render_ = false;
	std::size_t sections_ = 0;
	std::size_t nested_sections_ = 0;
	bool excluding_ = false;
	std::size_t wakes_ = 0;
};

} // namespace deluge::test
