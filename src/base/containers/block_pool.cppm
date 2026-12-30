/// @file
/// @brief Fixed-size blocks in chunks of memory their owner adds and removes, which the render takes and gives back.

export module deluge.base.containers.block_pool;

import std;
import deluge.base.contract;

export namespace deluge::base::containers {

/// @brief Fixed-size blocks, carved from chunks of memory the owner adds and removes.
/// @details The owner adds and removes chunks with the render held off; @ref take and @ref give touch only the free
/// lists and run in bounded time (@ref give finds its block's chunk among at most @ref kMaxChunks). A block never moves
/// while it is taken. Blocks of render-class chunks (on-chip memory) are handed out first, and spilled chunks are given
/// back first. The pool allocates nothing: the chunks are the owner's.
class BlockPool {
public:
	/// @brief The most chunks a pool holds.
	static constexpr std::size_t kMaxChunks = 32;

	/// @brief An empty pool.
	/// @param block_bytes Each block's size, rounded up to @p align (and to at least a pointer, which a free block
	/// holds).
	/// @param align Each block's alignment: a power of two, at least a pointer's.
	BlockPool(std::size_t block_bytes, std::size_t align)
	    : stride_{(std::max(block_bytes, sizeof(void*)) + align - 1) & ~(align - 1)}, align_{align} {
		contract::expects(std::has_single_bit(align) && align >= alignof(void*));
	}
	BlockPool(const BlockPool&) = delete;
	BlockPool& operator=(const BlockPool&) = delete;

	/// @brief [render held off] Carves @p chunk into blocks.
	/// @param chunk The memory; it stays the owner's, valid until @ref remove_free_chunk returns it.
	/// @param render_class Whether the chunk is on-chip memory, whose blocks go out first.
	/// @return False when the pool holds @ref kMaxChunks chunks or @p chunk holds no block.
	bool add_chunk(std::span<std::byte> chunk, bool render_class) {
		std::byte* first = aligned(chunk.data());
		const auto lead = static_cast<std::size_t>(first - chunk.data());
		const std::size_t blocks = chunk.size_bytes() < lead ? 0 : (chunk.size_bytes() - lead) / stride_;
		if (count_ == kMaxChunks || blocks == 0) {
			return false;
		}
		chunks_[count_++] = Chunk{.memory = chunk, .first = first, .blocks = blocks, .render_class = render_class};
		for (std::size_t b = blocks; b-- > 0;) {
			push(first + (b * stride_), render_class);
		}
		free_ += blocks;
		return true;
	}

	/// @brief [render held off] Takes out of the pool a chunk none of whose blocks is taken, a spilled one first.
	/// @return The chunk as @ref add_chunk was given it; empty when every chunk has a block taken.
	std::span<std::byte> remove_free_chunk() {
		std::size_t pick = count_;
		for (std::size_t i = 0; i < count_; i++) {
			if (chunks_[i].taken == 0 && (pick == count_ || (chunks_[pick].render_class && !chunks_[i].render_class))) {
				pick = i;
			}
		}
		if (pick == count_) {
			return {};
		}
		const Chunk chunk = chunks_[pick];
		unlink(chunk);
		free_ -= chunk.blocks;
		std::shift_left(chunks_.begin() + static_cast<std::ptrdiff_t>(pick),
		                chunks_.begin() + static_cast<std::ptrdiff_t>(count_), 1);
		chunks_[--count_] = Chunk{};
		return chunk.memory;
	}

	/// @brief [render] A block, a render-class one while there is one.
	/// @return The block; null when none is free.
	[[nodiscard]] void* take() {
		Node*& head = render_free_ != nullptr ? render_free_ : spill_free_;
		if (head == nullptr) {
			return nullptr;
		}
		Node* node = std::exchange(head, head->next);
		chunk_of(node).taken++;
		free_--;
		return node;
	}

	/// @brief [render] Gives back a block @ref take returned.
	/// @param block The block.
	void give(void* block) {
		Chunk& chunk = chunk_of(block);
		chunk.taken--;
		free_++;
		push(static_cast<std::byte*>(block), chunk.render_class);
	}

	/// @return The blocks free to take.
	[[nodiscard]] std::size_t free_blocks() const { return free_; }
	/// @return The blocks taken and not given back.
	[[nodiscard]] std::size_t taken() const {
		std::size_t n = 0;
		for (std::size_t i = 0; i < count_; i++) {
			n += chunks_[i].taken;
		}
		return n;
	}
	/// @return The chunks the pool holds.
	[[nodiscard]] std::size_t chunks() const { return count_; }
	/// @return The render-class chunks the pool holds.
	[[nodiscard]] std::size_t render_chunks() const {
		return static_cast<std::size_t>(std::ranges::count_if(std::span{chunks_}.first(count_),
		                                                      [](const Chunk& chunk) { return chunk.render_class; }));
	}
	/// @return Each block's size, its alignment included.
	[[nodiscard]] std::size_t block_bytes() const { return stride_; }
	/// @return Each block's alignment.
	[[nodiscard]] std::size_t align() const { return align_; }
	/// @return The bytes a chunk needs to hold @p blocks blocks wherever it starts.
	[[nodiscard]] std::size_t chunk_bytes(std::size_t blocks) const { return (blocks * stride_) + align_ - 1; }

private:
	/// A free block holds the next free one.
	struct Node {
		Node* next;
	};
	struct Chunk {
		std::span<std::byte> memory;
		std::byte* first = nullptr;
		std::size_t blocks = 0;
		std::size_t taken = 0;
		bool render_class = false;
	};

	[[nodiscard]] std::byte* aligned(std::byte* at) const {
		const auto raw = std::bit_cast<std::uintptr_t>(at);
		return at + (((raw + align_ - 1) & ~(align_ - 1)) - raw);
	}
	[[nodiscard]] static bool within(const Chunk& chunk, const void* block, std::size_t stride) {
		const auto* at = static_cast<const std::byte*>(block);
		return at >= chunk.first && at < chunk.first + (chunk.blocks * stride);
	}
	void push(std::byte* block, bool render_class) {
		Node*& head = render_class ? render_free_ : spill_free_;
		head = std::construct_at(reinterpret_cast<Node*>(block), Node{head});
	}
	Chunk& chunk_of(const void* block) {
		for (std::size_t i = 0; i < count_; i++) {
			if (within(chunks_[i], block, stride_)) {
				return chunks_[i];
			}
		}
		contract::expects(false); // a block this pool never gave
		std::unreachable();
	}
	/// Drops @p chunk's blocks from its free list.
	void unlink(const Chunk& chunk) {
		Node** link = chunk.render_class ? &render_free_ : &spill_free_;
		while (*link != nullptr) {
			if (within(chunk, *link, stride_)) {
				*link = (*link)->next;
			}
			else {
				link = &(*link)->next;
			}
		}
	}

	std::size_t stride_;
	std::size_t align_;
	std::array<Chunk, kMaxChunks> chunks_{};
	std::size_t count_ = 0;
	std::size_t free_ = 0;
	Node* render_free_ = nullptr;
	Node* spill_free_ = nullptr;
};

} // namespace deluge::base::containers
