/// @file
/// @brief The render's publication slot: an immutable value the render reads, a successor the render takes at its own
///        moment, and the value a take displaced — every replaced value retired through a policy that made room first.

export module deluge.base.concurrency.publication;
import std;

export namespace deluge::base::concurrency {

/// @brief How a slot retires a value it replaced: `room_for(old, successor)` retires' worth of room, made by
///        `reserve` (which may throw), then `retire(old, successor)`, which cannot fail. The successor is the value
///        that replaced @p old, or the current one for a discarded successor or a displaced value, so a policy can keep
///        what the two share.
template <class P, class T>
concept retire_policy = requires(P& policy, const T& old, T* owned, const T* successor, std::size_t n) {
	{ policy.room_for(old, successor) } -> std::convertible_to<std::size_t>;
	policy.reserve(n);
	{ policy.retire(owned, successor) } noexcept;
};

/// @brief Mechanism 1 of the publish spine (docs/dev/target_architecture.md §4.2): a value the interaction tier
///        builds and the render reads whole.
///
/// @par Contract
/// - **Readers.** `current()` and `staged()` are acquire loads, safe from any thread. The render reads `current()`
///   once per block and keeps the pointer for that block only.
/// - **The interaction tier publishes and stages.** `publish` replaces the current value; `stage` sets the
///   successor; `discard_staged` drops it; `retire_displaced` retires what a take displaced. Each retires through
///   the policy, into room its `reserve_*` made first. A `reserve_*` may throw and then changes nothing; the
///   operation after it cannot fail.
/// - **The render takes.** `take_staged` makes the successor current when the caller's predicate accepts it, and
///   parks the value it displaces for the interaction tier to retire: the render never frees. The interaction tier
///   may also take, with the render held off. Takes never overlap one another.
/// - **A take races the interaction tier safely.** It claims the successor with a compare-exchange, so a `stage` or
///   `discard_staged` that replaces it first wins and the take takes nothing. It takes nothing either while the last
///   take's displaced value still waits (a `stage` that overlapped that take retired nothing): parking two is not
///   possible, and freeing on the render is not allowed. A declined take leaves everything as it was.
/// - **Ownership.** The slot owns a mutable `T` and hands it out const; @p Delete frees one (a `T` made some other way
///   than `new` names its own). `withdraw_unretired` hands the current value back unretired, for an out-of-memory path
///   that must withdraw with no room; `release_all` hands everything to an owner that is going, which the render can
///   no longer reach. A slot destroyed while holding values frees them with @p Delete: the render must no longer reach
///   it then.
template <class T, retire_policy<T> Retire, class Delete = std::default_delete<T>>
requires std::invocable<Delete&, T*> && std::is_nothrow_default_constructible_v<Delete>
class Publication {
	static_assert(std::atomic<T*>::is_always_lock_free, "the render must never wait inside std::atomic");

public:
	/// @brief A value the slot takes ownership of.
	using Owned = std::unique_ptr<T, Delete>;

	/// @brief What `release_all` hands back.
	struct Released {
		T* current;
		T* staged;
		T* displaced;
	};

	constexpr explicit Publication(Retire policy = Retire{}) noexcept(std::is_nothrow_move_constructible_v<Retire>)
	    : policy_{std::move(policy)} {}
	Publication(const Publication&) = delete;
	Publication& operator=(const Publication&) = delete;

	constexpr ~Publication() {
		const Released held = release_all();
		const Owned current{held.current};
		const Owned staged{held.staged};
		const Owned displaced{held.displaced};
	}

	/// @brief The value published, or none.
	[[nodiscard]] constexpr const T* current() const noexcept { return current_.load(std::memory_order_acquire); }

	/// @brief The successor waiting for a take, or none.
	[[nodiscard]] constexpr const T* staged() const noexcept { return staged_.load(std::memory_order_acquire); }

	/// @brief Whether a take's displaced value waits to be retired.
	[[nodiscard]] constexpr bool displaced_held() const noexcept {
		return displaced_.load(std::memory_order_acquire) != nullptr;
	}

	/// @brief [interaction] The value a take displaced, waiting to be retired, or none: to read before
	///        `retire_displaced` lets it go.
	[[nodiscard]] constexpr const T* displaced() const noexcept { return displaced_.load(std::memory_order_acquire); }

	/// @brief [interaction] Room for `publish(next)`: the current value, and the successor a take may make current
	///        first.
	/// @throws What the policy's reserve throws; nothing changes then.
	constexpr void reserve_publish(const T* next) {
		policy_.reserve(room(current_.load(std::memory_order_acquire), next)
		                + room(staged_.load(std::memory_order_acquire), next));
	}

	/// @brief [interaction] Room for `stage` or `discard_staged`: the displaced value, the waiting successor, and the
	///        current value a take may displace first.
	/// @throws What the policy's reserve throws; nothing changes then.
	constexpr void reserve_stage() {
		const T* current = current_.load(std::memory_order_acquire);
		const T* staged = staged_.load(std::memory_order_acquire);
		policy_.reserve(room(displaced_.load(std::memory_order_acquire), current) + room(staged, current)
		                + (staged != nullptr ? room(current, staged) : 0));
	}

	/// @brief [interaction] Room for `retire_displaced`: the displaced value, and the current value a take may displace
	///        first.
	/// @throws What the policy's reserve throws; nothing changes then.
	constexpr void reserve_displaced() {
		const T* current = current_.load(std::memory_order_acquire);
		const T* staged = staged_.load(std::memory_order_acquire);
		policy_.reserve(room(displaced_.load(std::memory_order_acquire), current)
		                + (staged != nullptr ? room(current, staged) : 0));
	}

	/// @brief [interaction] Make @p next current (none withdraws) and retire the value it replaces.
	///        Room: `reserve_publish`.
	constexpr void publish(Owned next) noexcept {
		T* incoming = next.release();
		// Release, so a reader's acquire load sees all of *incoming.
		if (T* old = current_.exchange(incoming, std::memory_order_acq_rel)) {
			policy_.retire(old, incoming);
		}
	}

	/// @brief [interaction] Retire the displaced value, then make @p next the successor, retiring an older one.
	///        Room: `reserve_stage`.
	constexpr void stage(Owned next) noexcept {
		retire_displaced();
		if (T* old = staged_.exchange(next.release(), std::memory_order_acq_rel)) {
			policy_.retire(old, current_.load(std::memory_order_acquire));
		}
	}

	/// @brief [interaction] Retire the successor, which will not be taken. Room: `reserve_stage`.
	constexpr void discard_staged() noexcept {
		if (T* old = staged_.exchange(nullptr, std::memory_order_acq_rel)) {
			policy_.retire(old, current_.load(std::memory_order_acquire));
		}
	}

	/// @brief [interaction] Retire what a take displaced. Room: `reserve_displaced` or `reserve_stage`.
	constexpr void retire_displaced() noexcept {
		if (T* old = displaced_.exchange(nullptr, std::memory_order_acq_rel)) {
			policy_.retire(old, current_.load(std::memory_order_acquire));
		}
	}

	/// @brief [audio], or [interaction] with the render held off: make the successor current when @p accept accepts it.
	/// @return Whether it was taken: not when none waits, @p accept refuses it, a `stage` or `discard_staged` replaced
	///         it meanwhile, or the last take's displaced value still waits.
	template <std::predicate<const T&> Accept>
	constexpr bool take_staged(Accept accept) noexcept(std::is_nothrow_invocable_v<Accept&, const T&>) {
		T* next = staged_.load(std::memory_order_acquire);
		if (next == nullptr || displaced_.load(std::memory_order_acquire) != nullptr
		    || !std::invoke(accept, std::as_const(*next))) {
			return false;
		}
		// The claim: a stage or discard that exchanged the successor out first keeps it, and retires it.
		if (!staged_.compare_exchange_strong(next, nullptr, std::memory_order_acq_rel, std::memory_order_acquire)) {
			return false;
		}
		// Only a take sets the displaced slot, and takes never overlap, so it is still empty here.
		displaced_.store(current_.exchange(next, std::memory_order_acq_rel), std::memory_order_release);
		return true;
	}

	/// @brief [interaction] Withdraw the current value without retiring it; the caller owns it now (an out-of-memory
	///        path lets it go, as nothing can free it safely without room).
	[[nodiscard]] constexpr T* withdraw_unretired() noexcept {
		return current_.exchange(nullptr, std::memory_order_acq_rel);
	}

	/// @brief [interaction] Hand every value to the caller, the slot left empty: for an owner the render can no
	///        longer reach.
	[[nodiscard]] constexpr Released release_all() noexcept {
		return Released{.current = current_.exchange(nullptr, std::memory_order_acq_rel),
		                .staged = staged_.exchange(nullptr, std::memory_order_acq_rel),
		                .displaced = displaced_.exchange(nullptr, std::memory_order_acq_rel)};
	}

private:
	/// @brief The room retiring @p old in favour of @p successor takes; none for no value.
	[[nodiscard]] constexpr std::size_t room(const T* old, const T* successor) {
		return old != nullptr ? static_cast<std::size_t>(policy_.room_for(*old, successor)) : 0;
	}

	[[no_unique_address]] Retire policy_;
	std::atomic<T*> current_{nullptr};
	std::atomic<T*> staged_{nullptr};
	std::atomic<T*> displaced_{nullptr};
};

} // namespace deluge::base::concurrency
