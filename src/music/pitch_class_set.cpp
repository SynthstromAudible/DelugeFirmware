module;

#include "base/panic.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>

module deluge.music;

namespace deluge::music {

std::optional<uint8_t> PitchClassSet::nth(uint8_t index) const {
	uint8_t seen = 0;
	for (const uint8_t pc : *this) {
		if (seen == index) {
			return pc;
		}
		++seen;
	}
	return std::nullopt;
}

uint8_t PitchClassSet::at(uint8_t index) const {
	const std::optional<uint8_t> pc = nth(index);
	if (!pc) {
		FREEZE_WITH_ERROR("PC02");
		return 0;
	}
	return *pc;
}

uint8_t PitchClassSet::degrees_below(uint8_t pc) const {
	const auto below = static_cast<uint16_t>(bits_ & ~(0xFFFFU << pc));
	return static_cast<uint8_t>(std::popcount(below));
}

std::optional<uint8_t> PitchClassSet::degree_of(uint8_t pc) const {
	if (!contains(pc)) {
		return std::nullopt;
	}
	return degrees_below(pc);
}

std::optional<uint8_t> PitchClassSet::highest_not_in(PitchClassSet used) const {
	const auto left = static_cast<uint16_t>(bits_ & ~used.bits_);
	return from_bits(left).highest();
}

uint8_t PitchClassSet::scale_size() const {
	PitchClassSet with_root = *this;
	with_root.add(0);
	return with_root.count();
}

int8_t PitchClassSet::majorness() const {
	int8_t majorness = 0;
	// The third decides.
	if (contains(4)) {
		majorness++;
	}
	if (contains(3)) {
		majorness--;
	}
	// On a tie, the second, sixth and seventh do.
	if (majorness == 0) {
		if (contains(1)) {
			majorness--;
		}
		if (contains(8)) {
			majorness--;
		}
		if (contains(9)) {
			majorness++;
		}
	}
	return majorness;
}

void PitchClassSet::add_major_dependent(uint8_t degree, bool prefer_higher, PitchClassSet present) {
	const uint8_t higher = degree + 1;
	if (present.contains(degree)) {
		add(degree);
		if (present.contains(higher)) {
			add(higher);
		}
	}
	else if (present.contains(higher) || prefer_higher) {
		add(higher);
	}
	else {
		add(degree);
	}
}

PitchClassSet PitchClassSet::rotated(uint8_t offset) const {
	offset = pitch_class(offset);
	if (offset == 0) {
		return *this;
	}
	const auto wrapped = static_cast<uint16_t>(bits_ >> (kSize - offset));
	return from_bits(static_cast<uint16_t>((bits_ << offset) | wrapped));
}

PitchClassSet PitchClassSet::implied_scale() const {
	const bool more_major = majorness() >= 0;
	PitchClassSet scale{0};
	// The second.
	scale.add_major_dependent(1, true, *this);
	// The third.
	scale.add_major_dependent(3, more_major, *this);
	// The fourth and fifth.
	if (contains(5)) {
		scale.add(5);
		if (contains(6)) {
			scale.add(6);
			if (contains(7)) {
				scale.add(7);
			}
		}
		else {
			scale.add(7);
		}
	}
	else if (contains(6)) {
		if (contains(7) || more_major) {
			scale.add(6);
			scale.add(7);
		}
		else {
			scale.add(5);
			scale.add(6);
		}
	}
	else {
		scale.add(5);
		scale.add(7);
	}
	// The sixth.
	scale.add_major_dependent(8, more_major, *this);
	// The seventh.
	scale.add_major_dependent(10, more_major, *this);
	return scale;
}

} // namespace deluge::music
