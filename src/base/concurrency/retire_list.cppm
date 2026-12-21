/// @file
/// @brief Deferred destruction: objects the render may still be reading, destroyed once its epoch proves it cannot.

export module deluge.base.concurrency.retire_list;
import std;
import deluge.base.contract;
import deluge.base.concurrency.snapshot_domain;

namespace deluge::base::concurrency {
using namespace deluge::site::literals;
} // namespace deluge::base::concurrency

export namespace deluge::base::concurrency {

/// @brief Objects handed over for destruction, each stamped with the render's epoch and destroyed by `reclaim` once
///        two blocks have begun since (see `SnapshotDomain`).
///
/// @par Contract
/// - **One thread.** The interaction tier alone calls every member.
/// - **Never run, nothing to wait for.** At epoch 0 the render has never run, so a retire destroys at once.
/// - **Room first where failure is not an option.** `reserve` makes room and may throw; `retire_reserved` then
///   cannot fail, and is a contract violation without room. `retire` grows as needed and may throw.
/// - **Re-entrancy.** A destroy may retire: the sweep re-reads the list each step and copies the entry it runs, so an
///   append, even a reallocating one, is kept. A destroy that reclaims does nothing: the outer sweep owns the list.
class RetireList {
public:
	/// @brief How an object is destroyed: its address, type-erased.
	using Destroy = void (*)(void*);

	/// @param domain The render's epoch; outlives this.
	constexpr explicit RetireList(const SnapshotDomain& domain) noexcept : domain_{&domain} {}

	/// @brief Room for @p more retires that cannot fail. Grows by at least half again, so single reserves reallocate
	///        a logarithmic number of times.
	/// @throws The allocator's exception when there is no room; nothing changes then.
	constexpr void reserve(std::size_t more) {
		const std::size_t needed = retired_.size() + more;
		if (needed > retired_.capacity()) {
			retired_.reserve(std::max(needed, retired_.capacity() + (retired_.capacity() / 2)));
		}
	}

	/// @brief Hand over @p object, destroyed by @p destroy once the render cannot be reading it; @p tag is handed back
	///        to `reclaim`'s predicate.
	/// @throws The allocator's exception when the list cannot grow; @p object is then still the caller's.
	constexpr void retire(void* object, Destroy destroy, std::uint64_t tag = 0) {
		const std::uint64_t epoch = stamp();
		if (epoch == 0) {
			destroy(object);
			return;
		}
		retired_.push_back(Entry{.object = object, .destroy = destroy, .epoch = epoch, .tag = tag});
	}

	/// @brief As `retire`, into room `reserve` made.
	// NOLINTNEXTLINE(bugprone-exception-escape): push_back below stays within the capacity the check proves.
	constexpr void retire_reserved(void* object, Destroy destroy, std::uint64_t tag = 0) noexcept {
		const std::uint64_t epoch = stamp();
		if (epoch == 0) {
			destroy(object);
			return;
		}
		contract::check(retired_.size() < retired_.capacity(), "retire_reserved with no room reserved"_f);
		retired_.push_back(Entry{.object = object, .destroy = destroy, .epoch = epoch, .tag = tag});
	}

	/// @brief Destroy every entry two or more epochs old.
	constexpr void reclaim() {
		reclaim([](std::uint64_t) { return true; });
	}

	/// @brief Destroy every entry two or more epochs old whose tag @p may_destroy accepts; keep the rest.
	template <std::predicate<std::uint64_t> MayDestroy>
	constexpr void reclaim(MayDestroy may_destroy) {
		if (reclaiming_) {
			return;
		}
		reclaiming_ = true;
		const std::uint64_t epoch = domain_->audio_epoch();
		std::size_t kept = 0;
		// Indexed, re-reading size() each step: a destroy may append, and reallocate, under the sweep.
		for (std::size_t i = 0; i < retired_.size(); ++i) { // NOLINT(modernize-loop-convert)
			const Entry entry = retired_[i];                // a copy, for the same reason
			if (entry.epoch + 2 <= epoch && std::invoke(may_destroy, entry.tag)) {
				entry.destroy(entry.object);
			}
			else {
				retired_[kept++] = entry;
			}
		}
		retired_.resize(kept);
		reclaiming_ = false;
	}

	/// @brief How many entries wait.
	[[nodiscard]] constexpr std::size_t size() const noexcept { return retired_.size(); }

private:
	struct Entry {
		void* object;
		Destroy destroy;
		std::uint64_t epoch;
		std::uint64_t tag;
	};

	/// @brief The epoch to stamp with, read after the fence `SnapshotDomain::advance_epoch` pairs with.
	[[nodiscard]] constexpr std::uint64_t stamp() const noexcept {
		std::atomic_thread_fence(std::memory_order_seq_cst);
		return domain_->audio_epoch();
	}

	const SnapshotDomain* domain_;
	std::vector<Entry> retired_;
	bool reclaiming_ = false;
};

} // namespace deluge::base::concurrency
