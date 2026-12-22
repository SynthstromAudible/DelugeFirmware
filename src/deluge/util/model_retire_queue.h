#pragma once

/// @file
/// @brief ModelRetireQueue: model payloads let go of while the render may read them, held by their own links until the
///        render has begun two blocks since.

#include "project/model_memory.h"
import std.compat;
import deluge.base.concurrency.snapshot_domain;

namespace deluge::util {

/// @brief Payloads waiting for the render to move past them, threaded through each payload's own RetireLink, so a
///        retire never allocates and a burst of any size is held.
///
///        The same two-block rule as RetireList (src/base/concurrency/retire_list.cppm): a stamp read at retire() can
///        under-count the render's progress by one block. Payloads wait in the order they came, which is stamp order,
///        so reclaim() frees from the front and stops at the first that must still wait.
///
///        [task] only: retire() and reclaim() run on one tier. A destroy may retire another payload (a payload holding
///        a Shared lets go of it as it goes): it joins the back with a fresh stamp, so a payload nested d deep is freed
///        about 2d blocks after the outermost is let go of, one level per reclaim past its two blocks.
class ModelRetireQueue {
public:
	explicit ModelRetireQueue(const base::concurrency::SnapshotDomain& domain) noexcept : domain_{domain} {}
	ModelRetireQueue(const ModelRetireQueue&) = delete;
	ModelRetireQueue& operator=(const ModelRetireQueue&) = delete;

	/// @brief Hold @p link's payload until the render has begun two blocks since; destroy it now if the render has
	///        never run (no reader).
	void retire(project::RetireLink* link) noexcept {
		// Paired with the seq_cst fence in SnapshotDomain::advance_epoch(), as in RetireList::retire()
		std::atomic_thread_fence(std::memory_order_seq_cst);
		const std::uint64_t epoch = domain_.audio_epoch();
		if (epoch == 0) {
			link->destroy(link);
			return;
		}
		link->epoch = static_cast<std::uint32_t>(epoch);
		link->next = nullptr;
		if (tail_ != nullptr) {
			tail_->next = link;
		}
		else {
			head_ = link;
		}
		tail_ = link;
		++size_;
		if (size_ > most_pending_) {
			most_pending_ = size_;
		}
	}

	/// @brief Destroy every payload the render has begun two blocks since, front first.
	void reclaim() noexcept {
		const std::uint64_t epoch = domain_.audio_epoch();
		while (head_ != nullptr && two_blocks_since(head_->epoch, epoch)) {
			project::RetireLink* link = head_;
			head_ = link->next;
			if (head_ == nullptr) {
				tail_ = nullptr;
			}
			--size_;
			link->destroy(link); // may retire() more onto the back, stamped now
		}
	}

	/// @brief Whether the render has begun two blocks since a payload was stamped: a link keeps the stamp's low 32 bits
	///        (a payload waits a few blocks, far less than the 2^31 the difference covers).
	/// @param stamp The low 32 bits of the epoch the payload was let go of at.
	/// @param epoch The epoch now.
	/// @return Whether it may be destroyed.
	[[nodiscard]] static constexpr bool two_blocks_since(std::uint32_t stamp, std::uint64_t epoch) noexcept {
		return static_cast<std::int32_t>(static_cast<std::uint32_t>(epoch) - stamp) >= 2;
	}

	/// @return How many payloads wait.
	[[nodiscard]] std::size_t size() const noexcept { return size_; }
	/// @return The most payloads that have waited at once.
	[[nodiscard]] std::size_t most_pending() const noexcept { return most_pending_; }

private:
	const base::concurrency::SnapshotDomain& domain_;
	project::RetireLink* head_{nullptr};
	project::RetireLink* tail_{nullptr};
	std::size_t size_{0};
	std::size_t most_pending_{0};
};

} // namespace deluge::util
