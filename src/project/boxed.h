#pragma once

/// @file
/// @brief Boxed<T>: an optional value held out of line, so a record that rarely holds it stays small.

#include <memory>
#include <utility>

namespace deluge::project {

/// @brief An optional @p T on the heap: copied and compared by value, empty until emplaced. A record that carries a
///        large part only some of its instances hold keeps that part here, so each record pays one pointer.
template <class T>
class Boxed {
public:
	Boxed() = default;
	Boxed(const Boxed& other) : value_{other.value_ ? std::make_unique<T>(*other.value_) : nullptr} {}
	Boxed& operator=(const Boxed& other) {
		if (this != &other) {
			value_ = other.value_ ? std::make_unique<T>(*other.value_) : nullptr;
		}
		return *this;
	}
	Boxed(Boxed&&) noexcept = default;
	Boxed& operator=(Boxed&&) noexcept = default;
	~Boxed() = default;

	/// @brief Holds @p value.
	Boxed& operator=(T value) {
		emplace() = std::move(value);
		return *this;
	}

	[[nodiscard]] explicit operator bool() const noexcept { return value_ != nullptr; }
	[[nodiscard]] bool has_value() const noexcept { return value_ != nullptr; }
	[[nodiscard]] T& operator*() noexcept { return *value_; }
	[[nodiscard]] const T& operator*() const noexcept { return *value_; }
	[[nodiscard]] T* operator->() noexcept { return value_.get(); }
	[[nodiscard]] const T* operator->() const noexcept { return value_.get(); }

	/// @brief The value, made (default) when there is none.
	T& emplace() {
		if (!value_) {
			value_ = std::make_unique<T>();
		}
		return *value_;
	}
	/// @brief Holds nothing.
	void reset() noexcept { value_.reset(); }

	/// @brief Equal when both hold nothing, or both hold equal values.
	[[nodiscard]] bool operator==(const Boxed& other) const {
		return value_ == nullptr || other.value_ == nullptr ? value_ == other.value_ : *value_ == *other.value_;
	}

private:
	std::unique_ptr<T> value_;
};

} // namespace deluge::project
