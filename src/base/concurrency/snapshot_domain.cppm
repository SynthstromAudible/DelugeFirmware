/// @file
/// @brief The render's block epoch: what proves a retired object can no longer be read by the render.

export module deluge.base.concurrency.snapshot_domain;
import std;

export namespace deluge::base::concurrency {

/// @brief The render-block epoch of one audio domain. The render advances it once at the top of every block; the
///        interaction tier reads it to stamp what it retires and to decide what it may free.
///
/// @par Why it proves anything
/// The render stores each new epoch with release, before that block's reads; everything it read in earlier blocks is
/// sequenced before the store. An interaction thread that acquire-loads epoch E therefore *happens after* every read
/// the render made before block E: a happens-before edge, not a timing argument. A retired object stamped S is
/// unreachable once the epoch reaches S + 2: the stamp may lag the render by one block, which might have read the
/// object, and the block after that began without it.
class SnapshotDomain {
	static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "the render must never wait inside std::atomic");

public:
	/// @brief [audio] Begin a render block: once per block, before the block reads anything retirable.
	constexpr void advance_epoch() noexcept {
		// The render is the only writer, so its relaxed read of its own last value races nothing.
		epoch_.store(epoch_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
		// With the seq_cst fence RetireList takes before it reads the epoch, this orders the epoch store against a
		// retiring thread's unlink of an object (another atomic), which release/acquire alone does not: a retire
		// cannot stamp an object older than a block that has already read it.
		std::atomic_thread_fence(std::memory_order_seq_cst);
	}

	/// @brief [task] The current epoch, acquire.
	[[nodiscard]] constexpr std::uint64_t audio_epoch() const noexcept {
		return epoch_.load(std::memory_order_acquire);
	}

private:
	std::atomic<std::uint64_t> epoch_{0};
};

} // namespace deluge::base::concurrency
