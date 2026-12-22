/// @file
/// @brief A fixed-capacity, lock-free queue from one producer thread to one consumer thread, with no allocation.

export module deluge.base.concurrency.spsc_ring;
import std;

namespace deluge::base::concurrency {

/// @brief A capacity the index mask can wrap: a power of two.
template <std::size_t N>
concept power_of_two_capacity = std::has_single_bit(N);

} // namespace deluge::base::concurrency

export namespace deluge::base::concurrency {

/// @brief Up to @p N values of @p E queued from one producer to one consumer, lock-free and allocation-free: the
///        publish spine's event lane (docs/dev/target_architecture.md §4.2, mechanism 2).
///
/// @par Contract
/// - **One producer, one consumer.** One thread pushes; one thread pops and drains. The producer may also consume
///   while it holds the consumer out (an `AudioExcludedSection`), as then only one side consumes. Nothing checks
///   this at run time: the ring takes no thread library, so it builds on the device.
/// - **Full means refused.** `try_push` returns false and changes nothing; it never blocks, allocates or
///   overwrites. Whether to drop the value or fold it into one queued is the caller's choice.
/// - **Bounded consumption.** `drain` takes at most `max` values, so a burst of pushes cannot make one render block
///   do unbounded work.
///
/// @par Ordering
/// Each index has one writer: `tail_` the producer, `head_` the consumer. Each side reads its own index relaxed and
/// the other's with acquire, and stores its own with release after the slot access the store publishes: the
/// producer's makes the slot readable, the consumer's hands it back. There is no read-modify-write.
template <typename E, std::size_t N>
requires std::default_initializable<E> && std::movable<E> && power_of_two_capacity<N>
class SpscRing {
	// The consumer runs on the audio thread, which must never wait on a lock inside std::atomic.
	static_assert(std::atomic<std::size_t>::is_always_lock_free);

public:
	constexpr SpscRing() = default;
	SpscRing(const SpscRing&) = delete;
	SpscRing& operator=(const SpscRing&) = delete;

	/// @brief [task] Queue a copy of @p value.
	/// @return false, changing nothing, when the ring is full.
	[[nodiscard]] constexpr bool try_push(const E& value)
	requires std::copyable<E>
	{
		return push(value);
	}

	/// @brief [task] Queue @p value by move.
	/// @return false when the ring is full; @p value is then as it was.
	[[nodiscard]] constexpr bool try_push(E&& value) { return push(std::move(value)); }

	/// @brief [audio] Take the oldest value.
	/// @return It, or nothing when the ring is empty.
	[[nodiscard]] constexpr std::optional<E> try_pop() noexcept(std::is_nothrow_move_constructible_v<E>) {
		const std::size_t head = head_.load(std::memory_order_relaxed);
		if (head == tail_.load(std::memory_order_acquire)) {
			return std::nullopt;
		}
		std::optional<E> value{std::move(slots_[head & kMask])};
		head_.store(head + 1, std::memory_order_release);
		return value;
	}

	/// @brief [audio] Pass up to @p max of the oldest values, oldest first, to @p fn (taken by value, as it is called
	///        once per value) as rvalues; one acquire load and one release store for the batch.
	/// @return How many values were passed.
	template <std::invocable<E&&> F>
	constexpr std::size_t drain(F fn, std::size_t max) noexcept(std::is_nothrow_invocable_v<F&, E&&>) {
		const std::size_t head = head_.load(std::memory_order_relaxed);
		const std::size_t n = std::min(tail_.load(std::memory_order_acquire) - head, max);
		for (std::size_t i = 0; i < n; ++i) {
			std::invoke(fn, std::move(slots_[(head + i) & kMask]));
		}
		if (n > 0) {
			head_.store(head + n, std::memory_order_release);
		}
		return n;
	}

	/// @brief [audio] Whether the ring was empty when looked at; stale once the producer pushes.
	[[nodiscard]] constexpr bool empty() const noexcept {
		return head_.load(std::memory_order_relaxed) == tail_.load(std::memory_order_acquire);
	}

	/// @brief [task] [audio] How many values were queued when looked at; exact while the other side cannot run.
	[[nodiscard]] constexpr std::size_t size() const noexcept {
		return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
	}

	/// @brief The capacity, @p N.
	[[nodiscard]] static constexpr std::size_t capacity() noexcept { return N; }

private:
	static constexpr std::size_t kMask = N - 1;

	template <typename U>
	constexpr bool push(U&& value) {
		const std::size_t tail = tail_.load(std::memory_order_relaxed);
		if (tail - head_.load(std::memory_order_acquire) == N) {
			return false;
		}
		slots_[tail & kMask] = std::forward<U>(value);
		tail_.store(tail + 1, std::memory_order_release);
		return true;
	}

	std::array<E, N> slots_{};
	std::atomic<std::size_t> head_{0}; ///< The next slot to read; the consumer's.
	std::atomic<std::size_t> tail_{0}; ///< The next slot to write; the producer's.
};

} // namespace deluge::base::concurrency
