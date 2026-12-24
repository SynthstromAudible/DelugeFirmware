/// @file
/// @brief A vector whose capacity is part of its type: the elements live inline and nothing is allocated.

export module deluge.base.containers.fixed_vector;

import std;
import deluge.base.contract;

export namespace deluge::base::containers {

/// @brief Up to @p N elements of @p T, inline and in order.
/// @details The shell and the scenes own their queues and lists this way: they run without the heap, so every
/// container has a bound fixed at compile time. Appending past it is a result the caller handles, not an error. The
/// interface is the part of C++26's `std::inplace_vector` the callers need, so the type can give way to that one
/// where the standard library has it.
/// @tparam T The element: copyable, and default-initializable, since each slot holds a value from the start. The second
/// is not a constraint: a struct nested in the class that holds the vector, with default member initializers, is not
/// default-initializable until that class is complete, where the member is declared.
/// @tparam N The capacity.
template <typename T, std::size_t N>
requires std::copyable<T>
class FixedVector {
	using Slots = std::array<T, N>;

public:
	using value_type = T;
	using size_type = std::size_t;
	using iterator = Slots::iterator;
	using const_iterator = Slots::const_iterator;

	/// @brief The capacity: @p N.
	[[nodiscard]] static constexpr size_type capacity() noexcept { return N; }
	/// @brief How many elements it holds.
	[[nodiscard]] constexpr size_type size() const noexcept { return size_; }
	/// @brief Whether it holds none.
	[[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }

	/// @brief Appends a copy of @p value when there is room.
	/// @return The new element, or null when it already holds @p N (nothing is appended).
	constexpr T* try_push_back(const T& value) {
		if (size_ == N) {
			return nullptr;
		}
		slots_[size_] = value;
		return &slots_[size_++];
	}

	/// @brief Removes the last element.
	/// @pre Not empty.
	constexpr void pop_back() {
		contract::expects(size_ != 0);
		--size_;
	}

	/// @brief Removes every element; the capacity is unchanged.
	constexpr void clear() noexcept { size_ = 0; }

	/// @brief The element at @p index.
	/// @pre @p index < size().
	constexpr T& operator[](size_type index) {
		contract::expects(index < size_);
		return slots_[index];
	}
	/// @copydoc operator[]
	constexpr const T& operator[](size_type index) const {
		contract::expects(index < size_);
		return slots_[index];
	}

	/// @brief The first slot.
	constexpr T* data() noexcept { return slots_.data(); }
	/// @copydoc data
	constexpr const T* data() const noexcept { return slots_.data(); }

	/// @name Iteration over the elements held
	/// @{
	constexpr iterator begin() noexcept { return slots_.begin(); }
	constexpr iterator end() noexcept { return slots_.begin() + static_cast<std::ptrdiff_t>(size_); }
	constexpr const_iterator begin() const noexcept { return slots_.begin(); }
	constexpr const_iterator end() const noexcept { return slots_.begin() + static_cast<std::ptrdiff_t>(size_); }
	/// @}

	/// @brief Equal when both hold the same elements in the same order; the slots past size() play no part.
	friend constexpr bool operator==(const FixedVector& a, const FixedVector& b)
	requires std::equality_comparable<T>
	{
		return std::ranges::equal(a, b);
	}

private:
	Slots slots_{};
	size_type size_ = 0;
};

} // namespace deluge::base::containers
