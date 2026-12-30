// deluge.base.containers.block_pool: fixed-size blocks in chunks the owner adds, which the render takes and gives.
#include <cppspec.hpp>

import std;
import deluge.base.containers.block_pool;

using deluge::base::containers::BlockPool;

namespace {

/// A chunk of memory for the pool, 16-byte aligned like the heaps' blocks.
struct Chunk {
	alignas(16) std::array<std::byte, 1024> bytes{};
	std::span<std::byte> span() { return bytes; }
	[[nodiscard]] bool holds(const void* block) const {
		const auto* at = static_cast<const std::byte*>(block);
		return at >= bytes.data() && at < bytes.data() + bytes.size();
	}
};

/// Takes every free block of @p pool.
std::vector<void*> drain(BlockPool& pool) {
	std::vector<void*> blocks;
	while (void* block = pool.take()) {
		blocks.push_back(block);
	}
	return blocks;
}

} // namespace

// clang-format off
describe block_pool("deluge.base.containers.BlockPool", $ {
	it("carves a chunk into aligned blocks, each handed out once", _ {
		BlockPool pool{304, 16};
		Chunk chunk;
		expect(pool.add_chunk(chunk.span(), true)).to_be_true();
		expect(pool.free_blocks()).to_equal(std::size_t{3});
		const std::vector<void*> blocks = drain(pool);
		const std::set<void*> distinct{blocks.begin(), blocks.end()};
		expect(distinct.size()).to_equal(std::size_t{3});
		for (void* block : blocks) {
			expect(reinterpret_cast<std::uintptr_t>(block) % 16).to_equal(std::uintptr_t{0});
			expect(chunk.holds(block)).to_be_true();
		}
		expect(pool.taken()).to_equal(std::size_t{3});
		expect(pool.free_blocks()).to_equal(std::size_t{0});
	});

	it("rounds a block up to its alignment", _ {
		BlockPool pool{300, 16};
		expect(pool.block_bytes()).to_equal(std::size_t{304});
	});

	it("refuses when empty and takes back what it gave", _ {
		BlockPool pool{304, 16};
		Chunk chunk;
		(void)pool.add_chunk(chunk.span(), true);
		const std::vector<void*> blocks = drain(pool);
		expect(pool.take()).to_be_null();
		pool.give(blocks.front());
		expect(pool.free_blocks()).to_equal(std::size_t{1});
		expect(pool.take()).to_equal(blocks.front());
	});

	it("hands out render-class blocks before spilled ones", _ {
		BlockPool pool{304, 16};
		Chunk spilled;
		Chunk render;
		(void)pool.add_chunk(spilled.span(), false);
		(void)pool.add_chunk(render.span(), true);
		expect(pool.render_chunks()).to_equal(std::size_t{1});
		for (int i = 0; i < 3; i++) {
			expect(render.holds(pool.take())).to_be_true();
		}
		expect(spilled.holds(pool.take())).to_be_true();
	});

	it("gives back only a chunk none of whose blocks is taken, a spilled one first", _ {
		BlockPool pool{304, 16};
		Chunk render;
		Chunk spilled;
		(void)pool.add_chunk(render.span(), true);
		(void)pool.add_chunk(spilled.span(), false);
		void* held = pool.take();
		expect(render.holds(held)).to_be_true();
		expect(pool.remove_free_chunk().data()).to_equal(spilled.bytes.data());
		expect(pool.remove_free_chunk().empty()).to_be_true();
		expect(pool.free_blocks()).to_equal(std::size_t{2});
		pool.give(held);
		expect(pool.remove_free_chunk().data()).to_equal(render.bytes.data());
		expect(pool.chunks()).to_equal(std::size_t{0});
		expect(pool.take()).to_be_null();
	});

	it("never hands out a block of a chunk it gave back", _ {
		BlockPool pool{304, 16};
		Chunk kept;
		Chunk gone;
		(void)pool.add_chunk(kept.span(), true);
		(void)pool.add_chunk(gone.span(), true);
		void* from_kept = nullptr;
		for (void* block : drain(pool)) {
			if (kept.holds(block) && from_kept == nullptr) {
				from_kept = block;
			}
			else {
				pool.give(block);
			}
		}
		// kept has a block taken, so gone is the chunk given back; none of its blocks stays on the free list
		expect(pool.remove_free_chunk().data()).to_equal(gone.bytes.data());
		for (void* block : drain(pool)) {
			expect(gone.holds(block)).to_be_false();
		}
		pool.give(from_kept);
	});

	it("refuses a chunk too small for one block, and one past its capacity", _ {
		BlockPool pool{304, 16};
		alignas(16) std::array<std::byte, 128> tiny{};
		expect(pool.add_chunk(tiny, true)).to_be_false();
		std::vector<Chunk> many(BlockPool::kMaxChunks + 1);
		for (std::size_t i = 0; i < BlockPool::kMaxChunks; i++) {
			expect(pool.add_chunk(many[i].span(), true)).to_be_true();
		}
		expect(pool.add_chunk(many.back().span(), true)).to_be_false();
		expect(pool.chunks()).to_equal(BlockPool::kMaxChunks);
	});

	it("counts the blocks a chunk holds, aligned anywhere", _ {
		BlockPool pool{304, 16};
		alignas(16) std::array<std::byte, 1024 + 8> bytes{};
		expect(pool.add_chunk(std::span{bytes}.subspan(8), true)).to_be_true(); // starts 8 bytes past alignment
		expect(pool.free_blocks()).to_equal(std::size_t{3});
		for (void* block : drain(pool)) {
			expect(reinterpret_cast<std::uintptr_t>(block) % 16).to_equal(std::uintptr_t{0});
		}
	});
});
// clang-format on

CPPSPEC_SPEC(block_pool)
