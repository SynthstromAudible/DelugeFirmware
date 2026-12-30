/// @file
/// @brief A newest-wins slot from one writer thread to one reader thread: a triple buffer of a trivially copyable
///        value, with no waiting and no allocation on either side.

export module deluge.base.concurrency.observation;
import std;

export namespace deluge::base::concurrency {

/// @brief The newest @p T one thread publishes, for one other thread to read: sampled state the render reports upward
///        for display (docs/dev/target_architecture.md §4.2, mechanism 4).
///
/// @par Contract
/// - **One writer, one reader.** One thread publishes ([audio]); one thread takes and reads ([task]). Nothing checks
///   this at run time: the slot takes no thread library, so it builds on the device.
/// - **Newest wins.** A publish the reader has not taken is replaced by the next one; a reader sees only the newest.
///   Use it for state to look at, never for a value the model must act on or a flow that must not drop: those stay
///   on the event ring (mechanism 2).
/// - **Neither side waits.** `publish` and `take_new` are each one copy and one atomic exchange; nothing allocates,
///   and a read is never torn.
///
/// @par Ordering
/// Three buffers: the writer owns one (the back), the reader owns one (the front), and the third is the middle, its
/// index held in `middle_` with a fresh bit. `publish` copies into the back, then exchanges the back into the middle
/// with the fresh bit set and takes the old middle as its new back. `take_new`, when the fresh bit is set, exchanges
/// its front into the middle (fresh bit clear) and takes the old middle as its new front. Both exchanges are
/// acquire-release: the writer's release makes its copy visible to the reader's acquire, and the reader's release
/// orders its last read of a buffer before the writer's acquire hands that buffer back to it to overwrite.
template <class T>
requires std::is_trivially_copyable_v<T> && std::default_initializable<T>
class Observation {
	// The writer runs on the audio thread, which must never wait on a lock inside std::atomic.
	static_assert(std::atomic<std::uint8_t>::is_always_lock_free);
	static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

public:
	constexpr Observation() = default;
	Observation(const Observation&) = delete;
	Observation& operator=(const Observation&) = delete;

	/// @brief [audio] Make @p value the newest: one copy and one atomic exchange; never waits.
	void publish(const T& value) noexcept {
		publish_with([&](T& back) noexcept { back = value; });
	}

	/// @brief [audio] Make the value @p fill writes the newest: @p fill (called as `fill(T&)`) writes it in place,
	///        over whatever that buffer held, so a large value with a part in use is not copied whole; then one atomic
	///        exchange. Never waits.
	template <class Fill>
	requires std::is_nothrow_invocable_v<Fill, T&>
	void publish_with(Fill&& fill) noexcept {
		std::forward<Fill>(fill)(buffers_[back_]);
		const std::uint8_t old = middle_.exchange(static_cast<std::uint8_t>(back_ | kFresh), std::memory_order_acq_rel);
		back_ = static_cast<std::uint8_t>(old & kIndex);
		sequence_.store(sequence_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
	}

	/// @brief [task] The newest published value, if one arrived since the reader last took one (by `take_new` or
	///        `latest`).
	/// @return It, or nothing when nothing new was published.
	[[nodiscard]] std::optional<T> take_new() noexcept {
		if (!swap_in()) {
			return std::nullopt;
		}
		return buffers_[front_];
	}

	/// @brief [task] The newest published value, taking it if it is new.
	/// @return It; a default @p T before anything is published.
	[[nodiscard]] T latest() noexcept {
		swap_in();
		return buffers_[front_];
	}

	/// @brief [task] The newest published value, taking it if it is new, read in place: valid until the reader's next
	///        take (by `take_new`, `latest` or this).
	/// @return It; a default @p T before anything is published.
	[[nodiscard]] const T& latest_ref() noexcept {
		swap_in();
		return buffers_[front_];
	}

	/// @brief [any] How many values have been published (wraps at 2³²); a reader compares it to its last to tell
	///        whether anything moved.
	[[nodiscard]] std::uint32_t sequence() const noexcept { return sequence_.load(std::memory_order_relaxed); }

private:
	static constexpr std::uint8_t kIndex = 0x03;
	static constexpr std::uint8_t kFresh = 0x04;

	/// @brief [task] Take the middle buffer as the front when it holds a publish not yet taken.
	/// @return Whether it did.
	bool swap_in() noexcept {
		if ((middle_.load(std::memory_order_relaxed) & kFresh) == 0) {
			return false;
		}
		const std::uint8_t old = middle_.exchange(front_, std::memory_order_acq_rel);
		front_ = static_cast<std::uint8_t>(old & kIndex);
		return true;
	}

	std::array<T, 3> buffers_{};
	std::uint8_t back_ = 0;  ///< The writer's buffer.
	std::uint8_t front_ = 1; ///< The reader's buffer.
	std::atomic<std::uint8_t> middle_{2};
	std::atomic<std::uint32_t> sequence_{0};
};

} // namespace deluge::base::concurrency
