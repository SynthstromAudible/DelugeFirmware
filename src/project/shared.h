#pragma once

/// @file
/// @brief Shared<T>: an immutable payload held by count, freed through the host's retire hook.

#include "project/model_memory.h"

#include <atomic>
#include <cstdint>
#include <new>
#include <utility>

namespace deluge::project {

/// @brief An immutable @p T that copies share. A holder writes it only through mutate(), and only while it is the
///        sole holder; anyone else copies it first. The last holder to go hands it to deluge_model_retire(), which
///        frees it once the render can no longer be reading it.
///
///        The count changes only on the tiers that edit the model, never on the render: the render reads a payload
///        it is given and holds none.
template <class T>
class Shared {
public:
	/// @brief Holds nothing.
	Shared() = default;

	/// @brief A fresh payload built from @p args, in model memory.
	/// @throws Whatever model_out_of_memory() throws when there is no room, or what @p T's constructor throws.
	template <class... Args>
	[[nodiscard]] static Shared make(Args&&... args) {
		void* memory = deluge_model_alloc(sizeof(Block), alignof(Block));
		if (memory == nullptr) [[unlikely]] {
			model_out_of_memory();
		}
		try {
			return Shared{new (memory) Block{std::forward<Args>(args)...}};
		} catch (...) {
			deluge_model_free(memory, alignof(Block));
			throw;
		}
	}

	Shared(const Shared& other) noexcept : block_{other.block_} { hold(); }
	Shared(Shared&& other) noexcept : block_{std::exchange(other.block_, nullptr)} {}
	Shared& operator=(const Shared& other) noexcept {
		if (this != &other) {
			Shared copy{other};
			swap(copy);
		}
		return *this;
	}
	Shared& operator=(Shared&& other) noexcept {
		Shared taken{std::move(other)};
		swap(taken);
		return *this;
	}
	~Shared() { release(); }

	void swap(Shared& other) noexcept { std::swap(block_, other.block_); }

	[[nodiscard]] const T& operator*() const { return block_->value; }
	[[nodiscard]] const T* operator->() const { return &block_->value; }
	/// @return The payload, or nullptr when this holds nothing.
	[[nodiscard]] const T* get() const { return block_ != nullptr ? &block_->value : nullptr; }
	[[nodiscard]] explicit operator bool() const { return block_ != nullptr; }

	/// @return Whether this is the payload's only holder.
	[[nodiscard]] bool unique() const {
		return block_ != nullptr && block_->count.load(std::memory_order_acquire) == 1;
	}

	/// @brief The payload, to write. Only the sole holder may write it (unique()).
	[[nodiscard]] T& mutate() { return block_->value; }

	/// @return Whether @p a and @p b hold the same payload.
	friend bool operator==(const Shared& a, const Shared& b) noexcept { return a.block_ == b.block_; }

private:
	struct Block {
		template <class... Args>
		explicit Block(Args&&... args) : value(std::forward<Args>(args)...) {}

		std::atomic<std::uint32_t> count{1};
		T value;
	};

	explicit Shared(Block* block) noexcept : block_{block} {}

	void hold() noexcept {
		if (block_ != nullptr) {
			block_->count.fetch_add(1, std::memory_order_relaxed);
		}
	}

	void release() noexcept {
		if (block_ != nullptr && block_->count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
			deluge_model_retire(block_, &destroy);
		}
		block_ = nullptr;
	}

	static void destroy(void* memory) noexcept {
		auto* block = static_cast<Block*>(memory);
		block->~Block();
		deluge_model_free(block, alignof(Block));
	}

	Block* block_{nullptr};
};

} // namespace deluge::project
