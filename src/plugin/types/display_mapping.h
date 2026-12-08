/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "plugin/types/sync.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace deluge::plugin {

/// @brief How a menu's value relates to the stored value(s), beyond UserScale's linear map.
enum class DisplayMappingKind : uint8_t {
	Linear,       ///< UserScale (and its sentinels)
	ClampHigh,    ///< Linear, but a stored value above the user scale's stored_max shows as `clamp_to`
	ChoiceOrder,  ///< a Choice (or a small Integer) whose menu lists its values in another order or a subset of
	              ///< them (menu index i → value order[i]); a value the order does not list shows as menu 0
	InvertedBool, ///< a Bool whose menu shows !stored (interpolation: menu 0 = Linear = stored 1)
	CombinedSync, ///< one menu value 0..27 (or the row's user range) over a syncLevel row and its partner syncType row
	TransposeCents, ///< one menu value transpose*100+cents over a transpose row and its partner cents row
	PhaseDegrees,   ///< a retrigger phase: −1 (0xFFFFFFFF) ↔ menu −1 (free), else degrees 0..360 ↔ phase/11930464
	Table,          ///< a lookup table: `table[i] << table_shift` is the stored value for menu step i
	Standard,       ///< a signed Q31 shown 0..50 (a param's standard menu): −2³¹ ↔ 0, 2³¹−1 ↔ 50
	Unsigned,       ///< an unsigned 32-bit fraction, stored as a signed integer, shown 0..50
	Pan,            ///< a signed Q31 shown −25..25 (a pan's menu)
	Fiftieths,      ///< a Q31 fraction 0..2³¹−1 shown 0..50, rounded to the nearest (the sidechain send's menu)
	KnobPosition,   ///< a Q31 knob shown as its top seven bits 0..127 and 128; menu 128 stores `clamp_to`
	FloatFraction,  ///< a Q31 fraction a record holds as a float: shown as round(fraction × user_max) in float, stored
	                ///< through the user scale (the reverb's fiftieths)
};

/// @brief Whether a mapping of @p kind reads one of DisplayMapping's shared fields.
[[nodiscard]] constexpr bool reads_a_field(DisplayMappingKind kind) {
	switch (kind) {
	case DisplayMappingKind::ClampHigh:
	case DisplayMappingKind::ChoiceOrder:
	case DisplayMappingKind::CombinedSync:
	case DisplayMappingKind::TransposeCents:
	case DisplayMappingKind::Table:
	case DisplayMappingKind::KnobPosition:
		return true;
	default:
		return false;
	}
}

/// @brief Never defined and never constexpr: DisplayMapping::of_kind calls it for a kind that reads a field, so
/// constant evaluation of that call fails.
void a_kind_that_reads_a_field_needs_its_field();

/// @brief A setting row's menu mapping. Only the fields its kind names are read, and they share storage.
struct DisplayMapping {
	DisplayMappingKind kind{DisplayMappingKind::Linear};
	uint8_t table_shift{0}; ///< Table: the left shift from a table value to the stored value
	/// The one field the kind reads; the kinds that read none leave `partner` empty.
	union {
		std::string_view partner{};     ///< CombinedSync / TransposeCents: the second row's path
		std::span<const uint8_t> order; ///< ChoiceOrder: the stored value for each menu index
		std::span<const int32_t> table; ///< Table: the table value for each menu step
		int32_t clamp_to; ///< ClampHigh: what a stored value above the user range shows as; KnobPosition: what the
		                  ///< top menu step stores
	};

	/// @brief A mapping of a kind that reads no field: Linear, InvertedBool, PhaseDegrees and the fixed-scale kinds.
	/// A kind that reads one (ClampHigh, ChoiceOrder, CombinedSync, TransposeCents, Table, KnobPosition) does not
	/// compile here: it takes a designated initializer naming its field.
	[[nodiscard]] static consteval DisplayMapping of_kind(DisplayMappingKind kind) {
		if (reads_a_field(kind)) {
			a_kind_that_reads_a_field_needs_its_field(); // not constexpr: constant evaluation stops here
		}
		return {.kind = kind, .partner = {}};
	}

	/// @brief The second row's path, for a two-row kind.
	/// @return `partner` for CombinedSync and TransposeCents, else empty.
	[[nodiscard]] constexpr std::string_view partner_path() const {
		return kind == DisplayMappingKind::CombinedSync || kind == DisplayMappingKind::TransposeCents
		           ? partner
		           : std::string_view{};
	}
};

/// @name Each two-row or non-linear kind's conversion, on bare values.
/// A Choice row's stored value is its choice index, so a sync type is 0 (even), 1 (triplet) or 2 (dotted).
/// @{

/// @brief The greatest combined sync menu value: the ninth dotted level.
inline constexpr int32_t kMaxCombinedSync = std::to_underlying(SyncType::Dotted) + kMaxSyncLevel - 1;

/// @brief The sync types in their rows' choice order.
inline constexpr std::array<SyncType, 3> kSyncTypeChoices{SyncType::Even, SyncType::Triplet, SyncType::Dotted};

/// @brief The choice index of sync type @p type among kSyncTypeChoices.
/// @param type A sync type.
/// @return The index of @p type in kSyncTypeChoices; 0 for a type it does not hold.
[[nodiscard]] constexpr int32_t sync_type_choice(SyncType type) {
	const auto* const found = std::ranges::find(kSyncTypeChoices, type);
	return found == kSyncTypeChoices.end() ? 0 : static_cast<int32_t>(found - kSyncTypeChoices.begin());
}

/// @brief The combined sync menu value for @p level of the type at choice index @p type_choice.
/// @param level       The sync level, 0 (off) to kMaxSyncLevel.
/// @param type_choice The sync type's choice index; one outside 0..2 counts as even.
/// @return `type + level - 1` for a triplet or dotted type, else @p level (so a triplet or dotted level 0 lands on the
///         even list's last value, as the legacy menus place it).
[[nodiscard]] constexpr int32_t combined_sync_menu(int32_t level, int32_t type_choice) {
	const bool in_range = type_choice >= 0 && type_choice < static_cast<int32_t>(kSyncTypeChoices.size());
	const SyncType type = in_range ? kSyncTypeChoices[static_cast<std::size_t>(type_choice)] : SyncType::Even;
	return std::to_underlying(type) + level - (type != SyncType::Even ? 1 : 0);
}

/// @brief How many combined sync values (level and type in one menu number) there are, 0 ("off") included.
inline constexpr int32_t kNumCombinedSyncValues = kMaxCombinedSync + 1;

/// @brief The lowest sync level a swing interval may take (an index of SyncLevel; 0 would be "off").
inline constexpr int32_t kMinSwingInterval = 1;
/// @brief The highest sync level a swing interval may take: an even level (triplet swing is not supported).
inline constexpr int32_t kMaxSwingInterval = std::to_underlying(SyncType::Triplet) - 1;
/// @brief How many sync levels a swing interval cycles through, "off" included.
inline constexpr int32_t kNumSwingIntervals = std::to_underlying(SyncType::Triplet);

/// @brief @p value wrapped into the swing intervals, skipping 0 ("off"): one past the last wraps to the first.
/// @param value A sync level, possibly out of range either way.
/// @return A level from kMinSwingInterval to kMaxSwingInterval.
[[nodiscard]] constexpr int32_t wrap_swing_interval(int32_t value) {
	const int32_t span = kNumSwingIntervals - 1;
	return (((value - 1) % span) + span) % span + 1;
}

/// @brief @p value clamped into the swing intervals.
/// @param value A sync level, possibly out of range either way.
/// @return A level from kMinSwingInterval to kMaxSwingInterval.
[[nodiscard]] constexpr int32_t clamp_swing_interval(int32_t value) {
	return std::clamp(value, kMinSwingInterval, kMaxSwingInterval);
}

/// @brief The sync level and type choice index for combined sync menu value @p menu.
/// @param menu A combined value, 0 to kMaxCombinedSync.
/// @return {level, type choice index}.
[[nodiscard]] constexpr std::pair<int32_t, int32_t> combined_sync_stored(int32_t menu) {
	constexpr int32_t kTriplet = std::to_underlying(SyncType::Triplet);
	constexpr int32_t kDotted = std::to_underlying(SyncType::Dotted);
	if (menu < kTriplet) {
		return {menu, 0};
	}
	if (menu < kDotted) {
		return {menu - kTriplet + 1, 1};
	}
	return {menu - kDotted + 1, 2};
}

/// @brief The transpose menu's value for @p transpose semitones and @p cents.
/// @param transpose Semitones.
/// @param cents     Cents, −50..50.
/// @return `transpose * 100 + cents`.
[[nodiscard]] constexpr int32_t transpose_cents_menu(int32_t transpose, int32_t cents) {
	return transpose * 100 + cents;
}

/// @brief Transpose menu value @p menu split into semitones and cents, the cents rounded to the nearest semitone's
/// −50..49 (a half-semitone rounds up).
/// @param menu The menu value in cents; it must exceed −25600.
/// @return {transpose, cents}.
[[nodiscard]] constexpr std::pair<int32_t, int32_t> transpose_cents_stored(int32_t menu) {
	constexpr int32_t kBias = 25600; // keeps the division's operand positive, so it rounds as a floor
	const int32_t biased = menu + kBias;
	const int32_t semitones = (biased + 50) / 100;
	return {semitones - kBias / 100, biased - semitones * 100};
}

/// @brief A retrigger phase's stored value for "free-running": 0xFFFFFFFF as a signed integer.
inline constexpr int32_t kPhaseFree = -1;
/// @brief The menu's value for a free-running phase.
inline constexpr int32_t kPhaseFreeMenu = -1;
/// @brief The phase step of one degree: 2^32 / 360, truncated.
inline constexpr uint32_t kPhasePerDegree = 11930464;
/// @brief The greatest degree the retrigger phase menu offers.
inline constexpr int32_t kMaxPhaseDegrees = 360;

/// @brief The retrigger phase menu's degrees for stored phase @p stored.
/// @param stored The 32-bit phase as a signed integer.
/// @return kPhaseFreeMenu for kPhaseFree, else the whole degrees the unsigned phase spans.
[[nodiscard]] constexpr int32_t phase_degrees_menu(int32_t stored) {
	if (stored == kPhaseFree) {
		return kPhaseFreeMenu;
	}
	return static_cast<int32_t>(static_cast<uint32_t>(stored) / kPhasePerDegree);
}

/// @brief The stored phase for menu degrees @p menu.
/// @param menu kPhaseFreeMenu or below for free-running, else degrees.
/// @return kPhaseFree, or `menu * kPhasePerDegree` as a signed integer.
[[nodiscard]] constexpr int32_t phase_degrees_stored(int32_t menu) {
	if (menu < 0) {
		return kPhaseFree;
	}
	return static_cast<int32_t>(static_cast<uint32_t>(menu) * kPhasePerDegree);
}

/// @brief The menu step whose table value is closest to @p stored, the first on a tie.
/// @param stored The stored value.
/// @param table  The table values, one per menu step.
/// @param shift  The left shift from a table value to the stored value.
/// @return The closest step's index, or 0 for an empty table.
[[nodiscard]] constexpr int32_t table_menu(int32_t stored, std::span<const int32_t> table, uint8_t shift) {
	const int64_t value = stored >> shift;
	int64_t best = -1;
	int32_t closest = 0;
	for (std::size_t i = 0; i < table.size(); ++i) {
		int64_t distance = value - table[i];
		if (distance < 0) {
			distance = -distance;
		}
		if (best < 0 || distance < best) {
			best = distance;
			closest = static_cast<int32_t>(i);
		}
	}
	return closest;
}

/// @brief The greatest menu value of the Standard, Unsigned and Fiftieths kinds (the firmware's kMaxMenuValue).
inline constexpr int32_t kMaxMenuSteps = 50;
/// @brief The greatest menu value of the Pan kind; its least is the negation.
inline constexpr int32_t kMaxPanSteps = kMaxMenuSteps / 2;
/// @brief The greatest menu value of the KnobPosition kind (the firmware's kMaxKnobPos).
inline constexpr int32_t kMaxKnobPosition = 128;

/// @brief The Standard menu's value for a signed Q31, rounded to the nearest step.
/// @param stored The Q31.
/// @return 0..kMaxMenuSteps.
[[nodiscard]] constexpr int32_t standard_menu(int32_t stored) {
	return static_cast<int32_t>(((int64_t{stored} + 2147483648) * kMaxMenuSteps + 2147483648) >> 32);
}

/// @brief The signed Q31 Standard menu value @p menu stores: the extremes at either end, else steps of 2³²/50.
/// @param menu 0..kMaxMenuSteps.
/// @return The Q31.
[[nodiscard]] constexpr int32_t standard_stored(int32_t menu) {
	if (menu == kMaxMenuSteps) {
		return 2147483647;
	}
	if (menu == 0) {
		return -2147483647 - 1;
	}
	return static_cast<int32_t>(static_cast<uint32_t>(menu) * 85899345u - 2147483648u);
}

/// @brief The Unsigned menu's value for a stored fraction, rounded to the nearest step.
/// @param stored The fraction's 32 bits as a signed integer.
/// @return 0..kMaxMenuSteps.
[[nodiscard]] constexpr int32_t unsigned_menu(int32_t stored) {
	return static_cast<int32_t>((int64_t{static_cast<uint32_t>(stored)} * kMaxMenuSteps + 2147483648) >> 32);
}

/// @brief The fraction Unsigned menu value @p menu stores, in steps of 2³²/50 (the top step wraps, as legacy's does).
/// @param menu 0..kMaxMenuSteps.
/// @return The fraction's 32 bits as a signed integer.
[[nodiscard]] constexpr int32_t unsigned_stored(int32_t menu) {
	return static_cast<int32_t>(static_cast<uint32_t>(menu) * 85899345u);
}

/// @brief The Pan menu's value for a signed Q31, rounded to the nearest step.
/// @param stored The Q31.
/// @return −kMaxPanSteps..kMaxPanSteps.
[[nodiscard]] constexpr int32_t pan_menu(int32_t stored) {
	return static_cast<int32_t>((int64_t{stored} * (kMaxPanSteps * 2) + 2147483648) >> 32);
}

/// @brief The signed Q31 Pan menu value @p menu stores: the extremes at either end, else steps of 2³¹/25.
/// @param menu −kMaxPanSteps..kMaxPanSteps.
/// @return The Q31.
[[nodiscard]] constexpr int32_t pan_stored(int32_t menu) {
	if (menu == kMaxPanSteps) {
		return 2147483647;
	}
	if (menu == -kMaxPanSteps) {
		return -2147483647 - 1;
	}
	return static_cast<int32_t>(menu * (2147483648 / (kMaxPanSteps * 2)) * 2);
}

/// @brief The Fiftieths menu's value for a Q31 fraction, rounded to the nearest fiftieth of 2³¹.
/// @param stored The fraction, 0..2³¹−1.
/// @return 0..kMaxMenuSteps.
[[nodiscard]] constexpr int32_t fiftieths_menu(int32_t stored) {
	return static_cast<int32_t>((int64_t{stored} * kMaxMenuSteps + 1073741824) >> 31);
}

/// @brief The Q31 fraction Fiftieths menu value @p menu stores: 2³¹−1 at the top, else steps of ⌈2³¹/50⌉.
/// @param menu 0..kMaxMenuSteps.
/// @return The fraction.
[[nodiscard]] constexpr int32_t fiftieths_stored(int32_t menu) {
	return menu == kMaxMenuSteps ? 2147483647 : menu * 42949673;
}

/// @brief The KnobPosition menu's value for a Q31 knob: its top seven bits.
/// @param stored The knob, 0..2³¹−1.
/// @return 0..127.
[[nodiscard]] constexpr int32_t knob_position_menu(int32_t stored) {
	return stored >> 24;
}

/// @brief The Q31 knob KnobPosition menu value @p menu stores.
/// @param menu    0..kMaxKnobPosition.
/// @param top     What the top step, kMaxKnobPosition, stores.
/// @return `menu << 24`, or @p top for the top step.
[[nodiscard]] constexpr int32_t knob_position_stored(int32_t menu, int32_t top) {
	return menu >= kMaxKnobPosition ? top : menu << 24;
}

/// @brief The FloatFraction menu's value: the fraction a record holds as a float, times @p steps, rounded half away
/// from zero in float arithmetic, as the reverb menus' `std::round` does.
/// @param stored The Q31 fraction, 0..2³¹−1.
/// @param steps  The menu's greatest value.
/// @return 0..@p steps.
[[nodiscard]] constexpr int32_t float_fraction_menu(int32_t stored, int32_t steps) {
	const float scaled = static_cast<float>(stored) / 2147483648.0f * static_cast<float>(steps);
	const auto whole = static_cast<int32_t>(scaled); // toward zero
	const float rest = scaled - static_cast<float>(whole);
	if (rest >= 0.5f) {
		return whole + 1;
	}
	if (rest <= -0.5f) {
		return whole - 1;
	}
	return whole;
}

/// @}

} // namespace deluge::plugin
