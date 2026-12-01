#pragma once

/// @file
/// @brief The record of one arpeggiator's settings: a clip's (in its value layer) or a kit row's (on its lane).
///
/// It holds what a menu sets, and what the arp generated (the randomizer's locked values, the note pattern) as a load
/// found it or as it was last taken from the arp, which goes on generating as it plays. The host values are held only
/// where they are settings (a MIDI or CV clip, a MIDI or gate kit row); on a sound they are params, and the record
/// leaves them absent.

#include "plugin/types/arp.h"
#include "project/boxed.h"
#include "serialization/schema/extras.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::project {

/// The values an arp's randomizer locks per set (the engine's RANDOMIZER_LOCK_MAX_SAVED_VALUES).
inline constexpr std::size_t kArpLockedValueCount = 16;
/// The randomizer sets an arp locks, in the order its file holds them: note, bass, swap, glide, reverse, chord,
/// ratchet, velocity spread, gate spread, octave spread.
inline constexpr std::size_t kArpLockedSetCount = 10;
/// The steps of an arp's note pattern (the engine's PATTERN_MAX_BUFFER_SIZE).
inline constexpr std::size_t kArpNotePatternLength = 16;

/// @brief The keys of one randomizer set's generated values: the param value they were locked at, and the values.
struct ArpLockedKeys {
	std::string_view last;
	std::string_view values;
};
/// The randomizer sets' keys, in the order the firmware writes them (kArpLockedSetCount of them).
inline constexpr std::array<ArpLockedKeys, kArpLockedSetCount> kArpLockedKeys{{
    {"lastLockedNoteProb", "lockedNoteProbArray"},
    {"lastLockedBassProb", "lockedBassProbArray"},
    {"lastLockedSwapProb", "lockedSwapProbArray"},
    {"lastLockedGlideProb", "lockedGlideProbArray"},
    {"lastLockedReverseProb", "lockedReverseProbArray"},
    {"lastLockedChordProb", "lockedChordProbArray"},
    {"lastLockedRatchetProb", "lockedRatchetProbArray"},
    {"lastLockedVelocitySpread", "lockedVelocitySpreadArray"},
    {"lastLockedGateSpread", "lockedGateSpreadArray"},
    {"lastLockedOctaveSpread", "lockedOctaveSpreadArray"},
}};

/// @brief What an arp generated as it played, as its file holds it: each randomizer set's locked values with the
///        param value they were locked at, and the note pattern.
struct ArpGenerated {
	std::array<uint32_t, kArpLockedSetCount> last_locked{};                            ///< `lastLocked…`
	std::array<std::array<int8_t, kArpLockedValueCount>, kArpLockedSetCount> locked{}; ///< `locked…Array`
	std::array<int8_t, kArpNotePatternLength> note_pattern{};                          ///< `notePattern`

	bool operator==(const ArpGenerated&) const = default;
};

/// @brief One arp's settings, each as its engine value.
struct ArpRecord {
	/// @name Settings every arp has
	/// @{
	uint8_t mode{plugin::kArpModeOff}; ///< `arpMode`, an index of kArpModeWords
	uint8_t octave_mode{0};            ///< `octaveMode`, an index of kArpOctaveModeWords
	uint8_t note_mode{0};              ///< `noteMode`, an index of kArpNoteModeWords
	uint8_t mpe_velocity{0};           ///< `mpeVelocity`, an index of kArpMpeVelocityWords
	uint8_t num_octaves{2};            ///< `numOctaves`, 1..8
	uint8_t step_repeat{1};            ///< `stepRepeat`, 1..8
	uint8_t chord_type{0};             ///< `chordType`, 0..kArpChordTypes-1
	uint8_t sync_level{0};             ///< `syncLevel`, the level itself (1..9, 0 = off)
	uint8_t sync_type{0};              ///< `syncType`, the stored number (0, 10, 19)
	bool randomizer_lock{false};       ///< `randomizerLock`
	bool kit_arp{true};                ///< `kitArp`: a kit row plays in its kit's arp
	/// @}

	/// @name Host values, held where they are settings
	/// File form: a signed 32-bit number, one per row of kArpHostRows in that order; read and written through
	/// host_value and set_host_value.
	/// @{
	uint16_t host_held{0};                                          ///< bit i: the record holds host value i
	std::array<int32_t, plugin::kArpHostRows.size()> host_values{}; ///< 0 where not held
	/// @}

	/// What the arp generated, as a load found it or as it was last taken from the arp that plays (the arp goes on
	/// generating as it plays); none where a file held none.
	Boxed<ArpGenerated> generated;

	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;

	bool operator==(const ArpRecord&) const = default;
};

static_assert(plugin::kArpHostRows.size() <= 16, "ArpRecord::host_held has a bit per host value");

/// @brief The index of host value @p path among kArpHostRows.
/// @param path A path of kArpHostRows.
/// @return Its index, or nullopt for a path that is not a host row.
[[nodiscard]] constexpr std::optional<size_t> host_index(std::string_view path) {
	for (size_t i = 0; i < plugin::kArpHostRows.size(); ++i) {
		if (plugin::kArpHostRows[i].path == path) {
			return i;
		}
	}
	return std::nullopt;
}

/// @brief The host value @p record holds at @p path.
/// @param record The record.
/// @param path   A path of kArpHostRows.
/// @return The value, or nullopt where the record holds none (or @p path is not a host row).
[[nodiscard]] constexpr std::optional<int32_t> host_value(const ArpRecord& record, std::string_view path) {
	const std::optional<size_t> i = host_index(path);
	return i && (record.host_held & (1u << *i)) != 0 ? std::optional<int32_t>{record.host_values[*i]} : std::nullopt;
}

/// @brief Hold @p value as @p record's host value at @p path, or forget it.
/// @param record The record.
/// @param path   A path of kArpHostRows; any other path changes nothing.
/// @param value  The value, or nullopt to hold none.
constexpr void set_host_value(ArpRecord& record, std::string_view path, std::optional<int32_t> value) {
	const std::optional<size_t> i = host_index(path);
	if (!i) {
		return;
	}
	const auto bit = static_cast<uint16_t>(1u << *i);
	record.host_held = value ? record.host_held | bit : record.host_held & ~bit;
	record.host_values[*i] = value.value_or(0);
}

/// @brief The preset @p record's fields make.
/// @param record The arp's record.
/// @return The preset's value, an index of kArpPresetWords.
[[nodiscard]] constexpr uint8_t preset_of(const ArpRecord& record) {
	return plugin::arp_preset_of(record.mode, record.octave_mode, record.note_mode);
}

} // namespace deluge::project
