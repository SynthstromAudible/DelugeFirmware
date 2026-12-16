module;

#include "base/panic.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>

export module deluge.music:pitch_class_set;

import :pitch;

export namespace deluge::music {

/// @brief A set of pitch classes within one octave: a key's mode, a scale's steps, the classes a clip uses.
///
/// Class 0 is the root when the set is a scale; class 1 is a step above it, and so on, up to kSize - 1. The set is
/// a value: a bitfield of kSize bits. Iterating it visits the present classes in ascending order.
class PitchClassSet {
public:
	/// @brief How many pitch classes an octave has: the set's universe.
	static constexpr uint8_t kSize = kStepsPerOctave;

	/// @brief Visits a set's present pitch classes in ascending order.
	class Iterator {
	public:
		using iterator_category = std::forward_iterator_tag;
		using value_type = uint8_t;
		using difference_type = std::ptrdiff_t;

		constexpr Iterator() = default;
		constexpr explicit Iterator(uint16_t remaining) : remaining_(remaining) {}
		[[nodiscard]] constexpr uint8_t operator*() const { return static_cast<uint8_t>(std::countr_zero(remaining_)); }
		constexpr Iterator& operator++() {
			remaining_ &= static_cast<uint16_t>(remaining_ - 1);
			return *this;
		}
		constexpr Iterator operator++(int) {
			Iterator before = *this;
			++*this;
			return before;
		}
		[[nodiscard]] constexpr bool operator==(const Iterator&) const = default;

	private:
		uint16_t remaining_{0}; ///< the classes not yet visited
	};

	/// @brief The empty set.
	constexpr PitchClassSet() = default;

	/// @brief The set of @p pitch_classes, each 0 to kSize - 1.
	constexpr PitchClassSet(std::initializer_list<uint8_t> pitch_classes) noexcept {
		for (const uint8_t pc : pitch_classes) {
			add(pc);
		}
	}

	/// @brief The set whose bit n says whether class n is present; bits from kSize up are dropped.
	[[nodiscard]] static constexpr PitchClassSet from_bits(uint16_t bits) {
		PitchClassSet set;
		set.bits_ = bits & kMask;
		return set;
	}

	/// @brief The set as a bitfield: bit n is set when class n is present.
	[[nodiscard]] constexpr uint16_t bits() const { return bits_; }

	/// @brief Adds class @p pc, which must be 0 to kSize - 1 (reduce a note with pitch_class() first).
	constexpr void add(uint8_t pc) noexcept {
		check(pc);
		bits_ = (bits_ | (1U << pc)) & kMask;
	}
	/// @brief Removes class @p pc, which must be 0 to kSize - 1.
	constexpr void remove(uint8_t pc) {
		check(pc);
		bits_ = (bits_ & ~(1U << pc)) & kMask;
	}
	/// @brief Whether class @p pc, which must be 0 to kSize - 1, is present.
	[[nodiscard]] constexpr bool contains(uint8_t pc) const {
		check(pc);
		return ((bits_ >> pc) & 1U) != 0;
	}

	/// @brief Adds a class read from an untrusted source (a song file), keeping the set ascending: a class at or
	///        below the highest present becomes the highest + 1, and a class above the top step becomes the top step.
	constexpr void add_ascending(uint8_t pc) {
		if (const std::optional<uint8_t> top = highest(); top && pc <= *top) {
			pc = static_cast<uint8_t>(*top + 1);
		}
		add(std::min<uint8_t>(pc, kSize - 1));
	}

	/// @brief The @p index'th present class, counting from 0 in ascending order; none past the count. For a scale
	///        with a root, the step of degree @p index above the root.
	[[nodiscard]] std::optional<uint8_t> nth(uint8_t index) const;
	/// @brief The @p index'th present class, where the caller knows @p index is below count(); freezes otherwise.
	[[nodiscard]] uint8_t at(uint8_t index) const;
	/// @brief How many present classes lie below @p pc, or none if @p pc is absent: its degree in a scale.
	[[nodiscard]] std::optional<uint8_t> degree_of(uint8_t pc) const;
	/// @brief How many present classes lie below @p pc, present or not: the degree @p pc would have if added.
	[[nodiscard]] uint8_t degrees_below(uint8_t pc) const;
	/// @brief The highest present class, or none for the empty set.
	[[nodiscard]] constexpr std::optional<uint8_t> highest() const {
		if (bits_ == 0) {
			return std::nullopt;
		}
		return static_cast<uint8_t>(15 - std::countl_zero(bits_));
	}
	/// @brief The highest class present here and absent from @p used, or none.
	[[nodiscard]] std::optional<uint8_t> highest_not_in(PitchClassSet used) const;

	/// @brief How many classes are present.
	[[nodiscard]] constexpr uint8_t count() const { return static_cast<uint8_t>(std::popcount(bits_)); }
	/// @brief Whether no class is present.
	[[nodiscard]] constexpr bool empty() const { return bits_ == 0; }
	/// @brief Makes every class present.
	constexpr void fill() { bits_ = kMask; }
	/// @brief Removes every class.
	constexpr void clear() { bits_ = 0; }
	/// @brief The size of the scale the set implies: its count with the root (class 0) added.
	[[nodiscard]] uint8_t scale_size() const;
	/// @brief How major the set sounds: positive for major, negative for minor, 0 when it cannot tell. The third
	///        decides; on a tie the second, sixth and seventh do.
	[[nodiscard]] int8_t majorness() const;
	/// @brief Whether every class present here is present in @p other.
	[[nodiscard]] constexpr bool is_subset_of(PitchClassSet other) const { return (other.bits_ & bits_) == bits_; }
	/// @brief The union of this set and @p other.
	[[nodiscard]] constexpr PitchClassSet operator|(PitchClassSet other) const {
		return from_bits(static_cast<uint16_t>(bits_ | other.bits_));
	}
	[[nodiscard]] constexpr bool operator==(const PitchClassSet&) const = default;

	/// @brief Adds class @p degree, @p degree + 1, or both, choosing as a scale built from @p present would: the
	///        classes @p present has, else the higher one when @p prefer_higher, else the lower one.
	void add_major_dependent(uint8_t degree, bool prefer_higher, PitchClassSet present);
	/// @brief The set moved up by @p offset steps, wrapping around the octave.
	[[nodiscard]] PitchClassSet rotated(uint8_t offset) const;
	/// @brief The seven-step scale the set implies, its major or minor variant chosen by majorness().
	[[nodiscard]] PitchClassSet implied_scale() const;

	[[nodiscard]] constexpr Iterator begin() const { return Iterator{bits_}; }
	[[nodiscard]] static constexpr Iterator end() { return Iterator{}; }

private:
	/// @brief Freezes on a class outside the octave: every caller passes a reduced class.
	static constexpr void check(uint8_t pc) noexcept {
		if (pc >= kSize) {
			FREEZE_WITH_ERROR("PC01");
		}
	}

	static constexpr uint16_t kMask = (1U << kSize) - 1; ///< the bits the classes use

	uint16_t bits_{0}; ///< bit n is set when class n is present
};

} // namespace deluge::music
