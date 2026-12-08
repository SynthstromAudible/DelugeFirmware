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

#include "plugin/types/display_mapping.h"
#include "plugin/types/setting_units.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace deluge::plugin {

/// @brief What a setting holds: one of an enum's names, an integer in a range, a bool, free text (a name), or a
/// structured value only its own Edit changes.
enum class SettingKind : uint8_t { Choice, Integer, Bool, Structured, Text };

/// @brief A menu value that stands for a stored value outside the linear mapping: max voices' "off" is user 0, stored
/// 127.
struct SettingSentinel {
	int32_t user{0};   ///< the value a menu shows
	int32_t stored{0}; ///< the value the setting stores
};

/// @brief How a menu's value maps onto the stored one: linearly from [user_min, user_max] onto [stored_min,
/// stored_max], except for the sentinels. All zero, with no sentinels, means the menu shows the stored value itself.
struct UserScale {
	int32_t user_min{0};
	int32_t user_max{0};
	int32_t stored_min{0};
	int32_t stored_max{0};
	std::span<const SettingSentinel> sentinels{};

	/// @brief Whether a menu shows the stored value itself, its sentinels aside (no user range of its own).
	[[nodiscard]] constexpr bool identity() const { return user_min == 0 && user_max == 0; }
};

/// @brief Who a setting is shown for: the facts about the owner that no setting of it holds.
///
/// Owner and Instrument overlap but say different things: Owner is the scope a menu edits, Instrument what plays the
/// notes there. A condition that turns on what plays the notes uses Instrument, so it holds whichever scope a host
/// passes; one that turns on the scope uses Owner.
///
/// @par Host contract
/// The one statement of what a host passes and answers; every other doc of a context or a reader points here.
///  - The pairs, per scope (context_is_coherent checks them):
///      - the song's own settings and effects: Owner Song, Instrument None;
///      - a track (a synth's sound, its effects, its name, a MIDI or CV track's device settings, an audio track's
///        input): Owner Track, Instrument the track's (Synth, Kit, Midi, Cv or Audio);
///      - a clip (its identity, its values, its arp, an audio clip's descriptor): Owner Clip, Instrument the track's
///        (Audio for an audio clip, Kit for the whole kit's clip values and arp);
///      - one kit lane (its sound, name, note row, arp): Owner KitLane, Instrument the lane's drum (SoundDrum,
///        MidiDrum or GateDrum);
///      - the whole kit's own effects: Owner Kit, Instrument Kit;
///      - the device's own settings, which no song holds: Owner Device, Instrument None.
///    Song and Device go with None alone and a drum with KitLane alone.
///  - `instrument` is required for every owner but Song and Device. A condition on what plays reads it, and None off
///    the song passes the kit gates (DX7, saturation) as if no kit played, so rows show where they should not.
///  - A SettingReader answers every path its owner's table holds, applicable or not, and never nullopt for one of
///    them: a Setting condition on a nullopt fails closed, which hides a row that should show. It answers nullopt only
///    for a path the owner does not hold.
///  - A reader answers with the held value whether or not the path applies: a plugin's applicable-only read would
///    hide a row's own gate (an oscillator's type in FM). Each plugin names its held read beside its table.
struct SettingContext {
	/// @brief The menu's editing scope: a track, one kit lane, the whole kit (its own effects), a clip, the song, or
	/// the device's own settings.
	enum class Owner : uint8_t { Track, KitLane, Kit, Clip, Song, Device };
	/// @brief What plays the owner's notes: its track's instrument, or on a kit lane, the lane's drum. None for the
	/// song and the device.
	enum class Instrument : uint8_t { None, Synth, Kit, SoundDrum, MidiDrum, GateDrum, Midi, Cv, Audio };
	Owner owner{Owner::Track};
	Instrument instrument{Instrument::None}; ///< required but for Song and Device; see the host contract
	bool audio_inputs_present{false};        ///< any audio input is plugged in
	/// The owner's sound sources that hold a loaded audio file, a bit each (bit 0 the first source); 0 off a sound.
	uint8_t loaded_sources{0};
};

/// @brief Whether @p context pairs its Owner with an Instrument the host contract allows.
/// @param context The context a host passes.
/// @return True when Song and Device have None alone, KitLane a drum alone (SoundDrum, MidiDrum or GateDrum),
///         Kit has Kit, and Track and Clip the track's instrument (Synth, Kit, Midi, Cv or Audio).
[[nodiscard]] constexpr bool context_is_coherent(const SettingContext& context) {
	using Owner = SettingContext::Owner;
	using Instrument = SettingContext::Instrument;
	switch (context.owner) {
	case Owner::Song:
	case Owner::Device:
		return context.instrument == Instrument::None;
	case Owner::Kit:
		return context.instrument == Instrument::Kit;
	case Owner::KitLane:
		return context.instrument == Instrument::SoundDrum || context.instrument == Instrument::MidiDrum
		       || context.instrument == Instrument::GateDrum;
	case Owner::Track:
	case Owner::Clip:
		return context.instrument == Instrument::Synth || context.instrument == Instrument::Kit
		       || context.instrument == Instrument::Midi || context.instrument == Instrument::Cv
		       || context.instrument == Instrument::Audio;
	}
	return false;
}

namespace setting_context_detail {

/// @brief Whether @p owner is an Owner enumerator. The switch names every one, so -Werror=switch makes a new
/// enumerator name itself here and so be counted.
[[nodiscard]] constexpr bool names_owner(SettingContext::Owner owner) {
	using Owner = SettingContext::Owner;
	switch (owner) {
	case Owner::Track:
	case Owner::KitLane:
	case Owner::Kit:
	case Owner::Clip:
	case Owner::Song:
	case Owner::Device:
		return true;
	}
	return false;
}

/// @brief Whether @p instrument is an Instrument enumerator, by the same switch rule as names_owner.
[[nodiscard]] constexpr bool names_instrument(SettingContext::Instrument instrument) {
	using Instrument = SettingContext::Instrument;
	switch (instrument) {
	case Instrument::None:
	case Instrument::Synth:
	case Instrument::Kit:
	case Instrument::SoundDrum:
	case Instrument::MidiDrum:
	case Instrument::GateDrum:
	case Instrument::Midi:
	case Instrument::Cv:
	case Instrument::Audio:
		return true;
	}
	return false;
}

/// @brief How many values of the uint8_t enum @p Enum @p names names, provided they run 0..count-1.
/// @return The count, or -1 when the named values leave a gap.
template <typename Enum, bool (*names)(Enum)>
[[nodiscard]] constexpr int32_t contiguous_count() {
	int32_t count = 0;
	for (int32_t value = 0; value <= std::numeric_limits<uint8_t>::max(); ++value) {
		if (names(static_cast<Enum>(value))) {
			if (value != count) {
				return -1;
			}
			++count;
		}
	}
	return count;
}

} // namespace setting_context_detail

/// @brief How many SettingContext::Owner values there are.
inline constexpr int32_t kOwnerCount =
    setting_context_detail::contiguous_count<SettingContext::Owner, setting_context_detail::names_owner>();
/// @brief How many SettingContext::Instrument values there are.
inline constexpr int32_t kInstrumentCount =
    setting_context_detail::contiguous_count<SettingContext::Instrument, setting_context_detail::names_instrument>();
static_assert(kOwnerCount > 0 && kInstrumentCount > 0, "Owner's and Instrument's values run from 0 with no gap");

/// @brief The sources a sound has, and so the bits SettingContext::loaded_sources uses.
inline constexpr std::size_t kMaxSoundSources = 2;

/// @brief One fact a setting's menu depends on. A condition holds when its subject's value is one of `values` (Is),
/// none of them (IsNot), or at least its one value (AtLeast, a Setting's alone). Build one with setting_is,
/// setting_is_not, setting_at_least, owner_is, owner_is_not, instrument_is, instrument_is_not, inputs_are,
/// source_loaded or never.
struct SettingCondition {
	/// @brief What the condition reads. Never reads nothing and holds for no one.
	enum class Subject : uint8_t { Setting, Owner, Instrument, InputsPresent, LoadedSources, Never };
	enum class Test : uint8_t { Is, IsNot, AtLeast };
	Subject subject{Subject::Setting};
	Test test{Test::Is};
	// NOLINTNEXTLINE(readability-redundant-member-init): a condition on no row leaves it out
	std::string_view path{}; ///< Setting: a row of the same owner (its stored value; a Choice row's index)
	/// Setting: stored values; Owner: SettingContext::Owner values; Instrument: SettingContext::Instrument values;
	/// InputsPresent: {1} or {0}; LoadedSources: SettingContext::loaded_sources masks. Never empty but for Never.
	// NOLINTNEXTLINE(readability-redundant-member-init): a Never condition leaves it out
	std::span<const int32_t> values{};
};

/// @brief The values inputs_are tests against.
inline constexpr std::array<int32_t, 1> kInputsPresentValue{1};
inline constexpr std::array<int32_t, 1> kInputsAbsentValue{0};
/// @brief For each source (row i), the loaded_sources masks in which it holds a loaded file: every mask of
/// kMaxSoundSources bits with bit i set.
inline constexpr auto kSourceLoadedMasks = [] {
	constexpr std::size_t kMasks = std::size_t{1} << kMaxSoundSources;
	std::array<std::array<int32_t, kMasks / 2>, kMaxSoundSources> masks{};
	for (std::size_t source = 0; source < kMaxSoundSources; ++source) {
		std::size_t n = 0;
		for (std::size_t mask = 0; mask < kMasks; ++mask) {
			if ((mask & (std::size_t{1} << source)) != 0) {
				masks[source][n++] = static_cast<int32_t>(mask);
			}
		}
	}
	return masks;
}();

/// @brief A condition that holds when the owner's setting @p path stores one of @p values.
[[nodiscard]] constexpr SettingCondition setting_is(std::string_view path, std::span<const int32_t> values) {
	return {.subject = SettingCondition::Subject::Setting,
	        .test = SettingCondition::Test::Is,
	        .path = path,
	        .values = values};
}
/// @brief A condition that holds when the owner's setting @p path stores at least @p least, a span of one value.
[[nodiscard]] constexpr SettingCondition setting_at_least(std::string_view path, std::span<const int32_t> least) {
	return {.subject = SettingCondition::Subject::Setting,
	        .test = SettingCondition::Test::AtLeast,
	        .path = path,
	        .values = least};
}
/// @brief A condition that holds when the owner's setting @p path stores none of @p values.
[[nodiscard]] constexpr SettingCondition setting_is_not(std::string_view path, std::span<const int32_t> values) {
	return {.subject = SettingCondition::Subject::Setting,
	        .test = SettingCondition::Test::IsNot,
	        .path = path,
	        .values = values};
}
/// @brief A condition that holds when the owner is one of @p values (SettingContext::Owner values).
[[nodiscard]] constexpr SettingCondition owner_is(std::span<const int32_t> values) {
	return {.subject = SettingCondition::Subject::Owner, .test = SettingCondition::Test::Is, .values = values};
}
/// @brief A condition that holds when the owner is none of @p values (SettingContext::Owner values).
[[nodiscard]] constexpr SettingCondition owner_is_not(std::span<const int32_t> values) {
	return {.subject = SettingCondition::Subject::Owner, .test = SettingCondition::Test::IsNot, .values = values};
}
/// @brief A condition that holds when what plays the owner's notes is one of @p values (SettingContext::Instrument
/// values).
[[nodiscard]] constexpr SettingCondition instrument_is(std::span<const int32_t> values) {
	return {.subject = SettingCondition::Subject::Instrument, .test = SettingCondition::Test::Is, .values = values};
}
/// @brief A condition that holds when what plays the owner's notes is none of @p values (SettingContext::Instrument
/// values).
[[nodiscard]] constexpr SettingCondition instrument_is_not(std::span<const int32_t> values) {
	return {.subject = SettingCondition::Subject::Instrument, .test = SettingCondition::Test::IsNot, .values = values};
}
/// @brief A condition that holds when the owner's sound source @p source (0 the first) holds a loaded audio file.
/// @pre @p source < kMaxSoundSources.
[[nodiscard]] constexpr SettingCondition source_loaded(std::size_t source) {
	return {.subject = SettingCondition::Subject::LoadedSources,
	        .test = SettingCondition::Test::Is,
	        .values = kSourceLoadedMasks[source]};
}
/// @brief A condition that holds when audio inputs are present (@p present true) or absent (false).
[[nodiscard]] constexpr SettingCondition inputs_are(bool present) {
	return {.subject = SettingCondition::Subject::InputsPresent,
	        .test = SettingCondition::Test::Is,
	        .values =
	            present ? std::span<const int32_t>{kInputsPresentValue} : std::span<const int32_t>{kInputsAbsentValue}};
}
/// @brief A condition that holds for no owner, no setting and no context: a choice or row a menu never offers.
[[nodiscard]] constexpr SettingCondition never() {
	return {.subject = SettingCondition::Subject::Never, .test = SettingCondition::Test::Is};
}

/// @brief The conditions under which one choice of a Choice row applies; every condition must hold.
struct ChoiceCondition {
	std::size_t choice;
	std::span<const SettingCondition> when;
};

/// @brief Reads the owner's settings by path, for evaluating Setting conditions. A function pointer plus its object;
/// host-side only, never part of a descriptor. What it must answer is SettingContext's host contract. A value it
/// cannot give (a path its owner does not hold, or no `read` at all) makes a Setting condition fail closed: the
/// condition does not hold, whichever its test.
struct SettingReader {
	/// The stored value at a path (a Choice row's index), or nullopt where the owner holds none.
	std::optional<int32_t> (*read)(const void* self, std::string_view path){nullptr};
	const void* self{nullptr}; ///< passed to read
	/// @param path The slash path of a setting.
	/// @return Its stored value, or nullopt where the owner holds none or the reader has no `read`.
	[[nodiscard]] constexpr std::optional<int32_t> operator()(std::string_view path) const {
		return read != nullptr ? read(self, path) : std::nullopt;
	}
};

/// @brief What only a few rows set: a display mapping other than Linear, and when the setting or its choices apply.
/// A row points at a static one, so the rows that need none pay one pointer.
struct SettingDescriptorExtras {
	DisplayMapping mapping{}; ///< how a menu's value maps onto what the row (and a partner) stores
	/// The conditions under which the setting applies; all must hold. Empty applies everywhere.
	std::span<const SettingCondition> applies_when{};
	/// Alternatives, one of which must hold besides applies_when: the setting applies where every condition of some
	/// alternative holds. Empty adds nothing.
	std::span<const std::span<const SettingCondition>> applies_any{};
	/// The conditions under which a Choice row's choices apply; a choice not listed applies everywhere.
	std::span<const ChoiceCondition> choice_when{};
};

/// @brief One non-param setting of a plugin or a model record, named by its slash path in the owner's state
/// element, with what a menu needs to show and edit it.
struct SettingInfo {
	std::string_view path;
	SettingKind kind{SettingKind::Integer};
	// NOLINTNEXTLINE(readability-redundant-member-init): a row of another kind leaves it out
	std::span<const std::string_view> choices{}; ///< Choice: the names a file writes
	int32_t min{0};                              ///< Integer: the least stored value
	int32_t max{0};                              ///< Integer: the greatest stored value
	UserScale user{};                            ///< Integer: how a menu's value maps onto the stored one
	int32_t default_value{0};                    ///< the stored value a new owner starts with
	SettingUnits units{SettingUnits::None};      ///< what a menu's value counts
	/// The row's mapping and applicability; nullptr is Linear, applying everywhere.
	const SettingDescriptorExtras* extras{nullptr};
};

// The device holds some 170 static rows and builds about 160 more at run time, so a field added to a row costs that
// many times its size; a row that grows on the 32-bit target fails here first.
static_assert(sizeof(void*) != 4 || sizeof(SettingInfo) == 64, "SettingInfo is 64 B on a 32-bit target");

/// @brief The Linear mapping a row without extras has.
inline constexpr DisplayMapping kLinearMapping{};

/// @brief @p row's display mapping.
/// @param row The setting's row.
/// @return Its extras' mapping, or kLinearMapping when it has none.
[[nodiscard]] constexpr const DisplayMapping& mapping_of(const SettingInfo& row) {
	return row.extras != nullptr ? row.extras->mapping : kLinearMapping;
}

/// @brief Whether @p condition holds.
/// @param condition What to test.
/// @param context   Who the setting is shown for.
/// @param reader    The owner's settings, read for a Setting condition.
/// @return Whether the subject's value is one of the condition's values (Is), none of them (IsNot) or at least its
///         value (AtLeast). A Setting the reader gives no value for does not hold; Never never holds.
[[nodiscard]] constexpr bool condition_holds(const SettingCondition& condition, const SettingContext& context,
                                             SettingReader reader) {
	int32_t subject = 0;
	switch (condition.subject) {
	case SettingCondition::Subject::Setting: {
		const std::optional<int32_t> value = reader(condition.path);
		if (!value) {
			return false;
		}
		subject = *value;
		break;
	}
	case SettingCondition::Subject::Owner:
		subject = static_cast<int32_t>(context.owner);
		break;
	case SettingCondition::Subject::Instrument:
		subject = static_cast<int32_t>(context.instrument);
		break;
	case SettingCondition::Subject::InputsPresent:
		subject = context.audio_inputs_present ? 1 : 0;
		break;
	case SettingCondition::Subject::LoadedSources:
		subject = context.loaded_sources;
		break;
	case SettingCondition::Subject::Never:
		return false;
	}
	if (condition.test == SettingCondition::Test::AtLeast) {
		return !condition.values.empty() && subject >= condition.values.front();
	}
	const bool among = std::ranges::find(condition.values, subject) != condition.values.end();
	return among == (condition.test == SettingCondition::Test::Is);
}

/// @brief Whether every condition of @p conditions holds.
/// @param conditions The conditions; none holds vacuously.
/// @param context    Who the setting is shown for.
/// @param reader     The owner's settings.
/// @return Whether all hold.
[[nodiscard]] constexpr bool conditions_hold(std::span<const SettingCondition> conditions,
                                             const SettingContext& context, SettingReader reader) {
	return std::ranges::all_of(
	    conditions, [&](const SettingCondition& condition) { return condition_holds(condition, context, reader); });
}

/// @brief Whether @p row's setting applies in @p context.
/// @param row     The setting's row.
/// @param context Who the setting is shown for.
/// @param reader  The owner's settings.
/// @return Whether its applies_when conditions all hold and, where it lists alternatives (applies_any), every
///         condition of one of them; true when it has neither. A Setting condition the reader cannot read does not
///         hold.
[[nodiscard]] constexpr bool setting_applies(const SettingInfo& row, const SettingContext& context,
                                             SettingReader reader) {
	if (row.extras == nullptr) {
		return true;
	}
	const auto holds = [&](std::span<const SettingCondition> conditions) {
		return conditions_hold(conditions, context, reader);
	};
	return holds(row.extras->applies_when)
	       && (row.extras->applies_any.empty() || std::ranges::any_of(row.extras->applies_any, holds));
}

/// @brief Whether @p row's choice @p choice applies in @p context.
/// @param row     The setting's row.
/// @param context Who the setting is shown for.
/// @param reader  The owner's settings.
/// @param choice  The choice's index.
/// @return Whether the conditions listed for the choice all hold; true when none are listed.
[[nodiscard]] constexpr bool setting_choice_applies(const SettingInfo& row, const SettingContext& context,
                                                    SettingReader reader, std::size_t choice) {
	if (row.extras == nullptr) {
		return true;
	}
	return std::ranges::all_of(row.extras->choice_when, [&](const ChoiceCondition& entry) {
		return entry.choice != choice || conditions_hold(entry.when, context, reader);
	});
}

/// @brief How many of @p row's choices apply in @p context.
/// @param row     A Choice row.
/// @param context Who the setting is shown for.
/// @param reader  The owner's settings.
/// @return The count of applicable choices.
[[nodiscard]] constexpr int32_t applicable_choice_count(const SettingInfo& row, const SettingContext& context,
                                                        SettingReader reader) {
	int32_t count = 0;
	for (std::size_t i = 0; i < row.choices.size(); ++i) {
		count += setting_choice_applies(row, context, reader, i) ? 1 : 0;
	}
	return count;
}

/// @brief A Choice row's menu value: the position of choice @p stored among the choices that apply.
/// @param row     A Choice row.
/// @param context Who the setting is shown for.
/// @param reader  The owner's settings.
/// @param stored  The stored choice index.
/// @return Its position, or nullopt where @p stored is out of range or does not apply.
[[nodiscard]] constexpr std::optional<int32_t> choice_position(const SettingInfo& row, const SettingContext& context,
                                                               SettingReader reader, int32_t stored) {
	if (stored < 0 || static_cast<std::size_t>(stored) >= row.choices.size()
	    || !setting_choice_applies(row, context, reader, static_cast<std::size_t>(stored))) {
		return std::nullopt;
	}
	int32_t position = 0;
	for (int32_t i = 0; i < stored; ++i) {
		position += setting_choice_applies(row, context, reader, static_cast<std::size_t>(i)) ? 1 : 0;
	}
	return position;
}

/// @brief The stored choice index a Choice row's menu @p position stands for.
/// @param row      A Choice row.
/// @param context  Who the setting is shown for.
/// @param reader   The owner's settings.
/// @param position A position among the choices that apply.
/// @return The choice index, or nullopt where @p position is outside the applicable choices.
[[nodiscard]] constexpr std::optional<int32_t> choice_at_position(const SettingInfo& row, const SettingContext& context,
                                                                  SettingReader reader, int32_t position) {
	if (position < 0) {
		return std::nullopt;
	}
	int32_t seen = 0;
	for (std::size_t i = 0; i < row.choices.size(); ++i) {
		if (setting_choice_applies(row, context, reader, i)) {
			if (seen == position) {
				return static_cast<int32_t>(i);
			}
			++seen;
		}
	}
	return std::nullopt;
}

/// @brief The row of @p table for @p path, or nullptr.
/// @param table The rows to search.
/// @param path  The slash path of the setting.
/// @return The matching row, or `nullptr` when none has that path.
[[nodiscard]] constexpr const SettingInfo* find_setting(std::span<const SettingInfo> table, std::string_view path) {
	for (const SettingInfo& row : table) {
		if (row.path == path) {
			return &row;
		}
	}
	return nullptr;
}

/// @brief The index @p path holds in @p pattern's `*` segment: `cv/1/transpose` holds 1 in `cv/*/transpose`.
/// @param pattern A slash path with exactly one `*`, standing for a decimal index.
/// @param path    A row's slash path.
/// @return The index, or nullopt where @p path is not @p pattern with a decimal index (no sign, no leading zero) in
///         place of its `*`, or @p pattern has no `*` or more than one.
[[nodiscard]] constexpr std::optional<std::size_t> index_in(std::string_view pattern, std::string_view path) {
	const std::size_t star = pattern.find('*');
	if (star == std::string_view::npos || pattern.find('*', star + 1) != std::string_view::npos) {
		return std::nullopt;
	}
	const std::string_view prefix = pattern.substr(0, star);
	const std::string_view suffix = pattern.substr(star + 1);
	if (path.size() <= prefix.size() + suffix.size() || !path.starts_with(prefix) || !path.ends_with(suffix)) {
		return std::nullopt;
	}
	const std::string_view digits = path.substr(prefix.size(), path.size() - prefix.size() - suffix.size());
	if (digits.size() > 1 && digits.front() == '0') {
		return std::nullopt;
	}
	std::size_t index = 0;
	for (const char c : digits) {
		if (c < '0' || c > '9' || index > (std::numeric_limits<std::size_t>::max() - 9) / 10) {
			return std::nullopt;
		}
		index = index * 10 + static_cast<std::size_t>(c - '0');
	}
	return index;
}

/// @brief Whether @p value is one @p row can store.
/// @param row   The setting's row.
/// @param value A stored value.
/// @return Whether it is a choice index (Choice), within min..max (Integer) or 0 or 1 (Bool); false for a Text or
///         Structured row.
[[nodiscard]] constexpr bool stores_value(const SettingInfo& row, int32_t value) {
	switch (row.kind) {
	case SettingKind::Choice:
		return value >= 0 && static_cast<std::size_t>(value) < row.choices.size();
	case SettingKind::Integer:
		return value >= row.min && value <= row.max;
	case SettingKind::Bool:
		return value == 0 || value == 1;
	case SettingKind::Structured:
	case SettingKind::Text:
		break;
	}
	return false;
}

/// @brief Whether @p condition is well formed against the table @p rows.
/// @param rows      The owner's table.
/// @param condition The condition.
/// @return For every subject but Never, at least one value (an empty Is holds for no one, which is Never's to say). For
///         Setting: its path names a row of @p rows that is not Structured or Text, and each value is one that row can
///         store. For Owner and Instrument: no path, and each value is one of the enum's. For InputsPresent: Is, no
///         path, and each value is 0 or 1. For LoadedSources: no path, and each value is a mask of kMaxSoundSources
///         bits. For Never: Is, no path and no values. AtLeast only on a Setting whose row is Integer, with exactly
///         one value.
[[nodiscard]] constexpr bool condition_is_valid(std::span<const SettingInfo> rows, const SettingCondition& condition) {
	const auto values_within = [&](int32_t least, int32_t greatest) {
		return condition.path.empty() && std::ranges::all_of(condition.values, [&](int32_t value) {
			       return value >= least && value <= greatest;
		       });
	};
	if (condition.subject != SettingCondition::Subject::Never && condition.values.empty()) {
		return false;
	}
	if (condition.test == SettingCondition::Test::AtLeast) {
		const SettingInfo* target =
		    condition.subject == SettingCondition::Subject::Setting ? find_setting(rows, condition.path) : nullptr;
		return target != nullptr && target->kind == SettingKind::Integer && condition.values.size() == 1
		       && stores_value(*target, condition.values.front());
	}
	switch (condition.subject) {
	case SettingCondition::Subject::Setting: {
		const SettingInfo* target = find_setting(rows, condition.path);
		return target != nullptr
		       && std::ranges::all_of(condition.values, [&](int32_t value) { return stores_value(*target, value); });
	}
	case SettingCondition::Subject::Owner:
		return values_within(0, kOwnerCount - 1);
	case SettingCondition::Subject::Instrument:
		return values_within(0, kInstrumentCount - 1);
	case SettingCondition::Subject::InputsPresent:
		return condition.test == SettingCondition::Test::Is && values_within(0, 1);
	case SettingCondition::Subject::LoadedSources:
		return values_within(0, (1 << kMaxSoundSources) - 1);
	case SettingCondition::Subject::Never:
		return condition.test == SettingCondition::Test::Is && condition.path.empty() && condition.values.empty();
	}
	return false;
}

/// @brief Whether every condition of every row in @p rows is well formed (condition_is_valid), its applies_any
/// alternatives included (none of them empty), every choice entry names a choice of its row, and no choice is listed
/// twice; for a static_assert per table, so a misspelt path or an out-of-range value fails to compile.
/// @param rows The table.
/// @return True when all hold.
[[nodiscard]] constexpr bool conditions_are_valid(std::span<const SettingInfo> rows) {
	const auto all_valid = [&](std::span<const SettingCondition> conditions) {
		return std::ranges::all_of(
		    conditions, [&](const SettingCondition& condition) { return condition_is_valid(rows, condition); });
	};
	for (const SettingInfo& row : rows) {
		if (row.extras == nullptr) {
			continue;
		}
		if (!all_valid(row.extras->applies_when)) {
			return false;
		}
		for (const std::span<const SettingCondition> alternative : row.extras->applies_any) {
			if (alternative.empty() || !all_valid(alternative)) {
				return false;
			}
		}
		const std::span<const ChoiceCondition> entries = row.extras->choice_when;
		for (std::size_t i = 0; i < entries.size(); ++i) {
			if (entries[i].choice >= row.choices.size() || !all_valid(entries[i].when)) {
				return false;
			}
			for (std::size_t j = i + 1; j < entries.size(); ++j) {
				if (entries[j].choice == entries[i].choice) {
					return false;
				}
			}
		}
	}
	return true;
}

/// @brief @p text as a whole decimal integer, or nothing.
/// @param text The text to parse; it must be entirely a decimal integer.
/// @return The parsed integer, or std::nullopt if @p text is not wholly one.
[[nodiscard]] inline std::optional<int64_t> whole_number(std::string_view text) {
	int64_t n = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), n);
	if (error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return n;
}

/// @brief Whether @p text is a value @p table's row for @p path allows: a choice's name, an integer in the row's
/// range, 0 or 1 for a bool, or any text for a text row. False for a structured row or a path the table does not hold.
/// @param table The setting table.
/// @param path  The setting's slash path.
/// @param text  The candidate value, as text.
/// @return Whether @p text is allowed.
[[nodiscard]] inline bool check_setting_text(std::span<const SettingInfo> table, std::string_view path,
                                             std::string_view text) {
	const SettingInfo* row = find_setting(table, path);
	if (row == nullptr) {
		return false;
	}
	switch (row->kind) {
	case SettingKind::Choice:
		return std::ranges::find(row->choices, text) != row->choices.end();
	case SettingKind::Integer: {
		const std::optional<int64_t> n = whole_number(text);
		return n && *n >= row->min && *n <= row->max;
	}
	case SettingKind::Bool:
		return text == "0" || text == "1";
	case SettingKind::Text:
		return true; // any text; the owner checks what it allows (a duplicate name)
	case SettingKind::Structured:
		break;
	}
	return false;
}

/// @brief The stored value @p text stands for in @p row: a Choice row's word gives its index, a Bool's "0" or "1" its
/// value, an Integer's whole number itself.
/// @param row  The setting's row.
/// @param text The value as a file writes it.
/// @return The stored value, or nullopt for text the row cannot hold or a Text or Structured row.
[[nodiscard]] inline std::optional<int32_t> stored_value(const SettingInfo& row, std::string_view text) {
	switch (row.kind) {
	case SettingKind::Choice: {
		const auto found = std::ranges::find(row.choices, text);
		return found != row.choices.end() ? std::optional<int32_t>{static_cast<int32_t>(found - row.choices.begin())}
		                                  : std::nullopt;
	}
	case SettingKind::Bool:
		return text == "0" ? std::optional<int32_t>{0} : text == "1" ? std::optional<int32_t>{1} : std::nullopt;
	case SettingKind::Integer: {
		const std::optional<int64_t> n = whole_number(text);
		return n ? std::optional<int32_t>{static_cast<int32_t>(*n)} : std::nullopt;
	}
	case SettingKind::Text:
	case SettingKind::Structured:
		break;
	}
	return std::nullopt;
}

/// @brief The text a file writes for stored value @p stored of @p row; the inverse of stored_value.
/// @param row     The setting's row.
/// @param stored  The stored value.
/// @param scratch Where an Integer's digits are written; 12 characters hold any int32_t.
/// @return The text (a Choice's word, "0"/"1", or the digits in @p scratch), or nullopt for a choice index the row
///         does not have, a Bool other than 0 or 1, a @p scratch too small, or a Text or Structured row.
[[nodiscard]] inline std::optional<std::string_view> stored_text(const SettingInfo& row, int32_t stored,
                                                                 std::span<char> scratch) {
	switch (row.kind) {
	case SettingKind::Choice:
		return stored >= 0 && static_cast<size_t>(stored) < row.choices.size()
		           ? std::optional<std::string_view>{row.choices[static_cast<size_t>(stored)]}
		           : std::nullopt;
	case SettingKind::Bool:
		return stored == 0   ? std::optional<std::string_view>{"0"}
		       : stored == 1 ? std::optional<std::string_view>{"1"}
		                     : std::nullopt;
	case SettingKind::Integer: {
		const auto [end, error] = std::to_chars(scratch.data(), scratch.data() + scratch.size(), stored);
		return error == std::errc{} ? std::optional<std::string_view>{std::string_view(scratch.data(), end)}
		                            : std::nullopt;
	}
	case SettingKind::Text:
	case SettingKind::Structured:
		break;
	}
	return std::nullopt;
}

/// @brief The least and greatest value @p row stores: a Choice's indices, a Bool's 0 and 1, an Integer's range.
/// @param row The setting's row.
/// @return {least, greatest}.
[[nodiscard]] constexpr std::pair<int32_t, int32_t> stored_bounds(const SettingInfo& row) {
	switch (row.kind) {
	case SettingKind::Choice:
		return {0, static_cast<int32_t>(row.choices.size()) - 1};
	case SettingKind::Bool:
		return {0, 1};
	case SettingKind::Integer:
	case SettingKind::Structured:
	case SettingKind::Text:
		break;
	}
	return {row.min, row.max};
}

/// @brief @p stored as a menu shows it.
/// @param row    The setting's row.
/// @param stored A value within the row's stored range.
/// @return The menu's value: a sentinel's user value, the linear mapping's, or @p stored itself with no user scale.
[[nodiscard]] constexpr int32_t to_user(const SettingInfo& row, int32_t stored) {
	for (const SettingSentinel& sentinel : row.user.sentinels) {
		if (sentinel.stored == stored) {
			return sentinel.user;
		}
	}
	const int64_t span_stored = int64_t{row.user.stored_max} - row.user.stored_min;
	if (row.user.identity() || span_stored == 0) {
		return stored;
	}
	const int64_t span_user = int64_t{row.user.user_max} - row.user.user_min;
	const int64_t offset = int64_t{stored} - row.user.stored_min;
	return static_cast<int32_t>(row.user.user_min + (offset * span_user + span_stored / 2) / span_stored);
}

/// @brief A menu's @p user value as the row stores it.
/// @param row  The setting's row.
/// @param user The menu's value.
/// @return The stored value, or nullopt where @p user is outside the row's user range (with no user scale, its stored
///         range).
[[nodiscard]] constexpr std::optional<int32_t> to_stored(const SettingInfo& row, int32_t user) {
	for (const SettingSentinel& sentinel : row.user.sentinels) {
		if (sentinel.user == user) {
			return sentinel.stored;
		}
	}
	if (row.user.identity()) {
		const auto [least, greatest] = stored_bounds(row);
		return (user >= least && user <= greatest) ? std::optional<int32_t>{user} : std::nullopt;
	}
	if (user < row.user.user_min || user > row.user.user_max) {
		return std::nullopt;
	}
	const int64_t span_user = int64_t{row.user.user_max} - row.user.user_min;
	if (span_user == 0) {
		return row.user.stored_min;
	}
	const int64_t span_stored = int64_t{row.user.stored_max} - row.user.stored_min;
	return static_cast<int32_t>(row.user.stored_min
	                            + (int64_t{user - row.user.user_min} * span_stored + span_user / 2) / span_user);
}

/// @brief @p stored as the row's menu shows it, through the row's display mapping.
/// @param row            The setting's row. A Choice row's stored value is its choice index.
/// @param stored         The row's stored value.
/// @param partner_stored The partner row's stored value, for CombinedSync (the sync type's choice index) and
///                       TransposeCents (the cents); ignored by the other kinds.
/// @return The menu's value. For a Choice row it is the choice index; a menu that filters choices uses
///         choice_position. ChoiceOrder gives 0 for a choice its order does not list.
[[nodiscard]] constexpr int32_t to_menu(const SettingInfo& row, int32_t stored, int32_t partner_stored = 0) {
	const DisplayMapping& mapping = mapping_of(row);
	switch (mapping.kind) {
	case DisplayMappingKind::Linear:
		break;
	case DisplayMappingKind::ClampHigh:
		for (const SettingSentinel& sentinel : row.user.sentinels) {
			if (sentinel.stored == stored) {
				return sentinel.user;
			}
		}
		if (stored > row.user.stored_max) {
			return mapping.clamp_to;
		}
		break;
	case DisplayMappingKind::ChoiceOrder:
		for (std::size_t i = 0; i < mapping.order.size(); ++i) {
			if (mapping.order[i] == stored) {
				return static_cast<int32_t>(i);
			}
		}
		return 0;
	case DisplayMappingKind::InvertedBool:
		return stored != 0 ? 0 : 1;
	case DisplayMappingKind::CombinedSync:
		return combined_sync_menu(stored, partner_stored);
	case DisplayMappingKind::TransposeCents:
		return transpose_cents_menu(stored, partner_stored);
	case DisplayMappingKind::PhaseDegrees:
		return phase_degrees_menu(stored);
	case DisplayMappingKind::Table:
		return table_menu(stored, mapping.table, mapping.table_shift);
	case DisplayMappingKind::Standard:
		return standard_menu(stored);
	case DisplayMappingKind::Unsigned:
		return unsigned_menu(stored);
	case DisplayMappingKind::Pan:
		return pan_menu(stored);
	case DisplayMappingKind::Fiftieths:
		return fiftieths_menu(stored);
	case DisplayMappingKind::KnobPosition:
		return knob_position_menu(stored);
	case DisplayMappingKind::FloatFraction:
		return float_fraction_menu(stored, row.user.user_max);
	}
	return to_user(row, stored);
}

/// @brief The least and greatest value @p row's menu offers, through its display mapping. For a Choice row they bound
/// the choice index; a menu that filters choices counts them with applicable_choice_count.
/// @param row The setting's row.
/// @return {least, greatest}: the user range and its sentinels (Linear, ClampHigh, FloatFraction; with no user
///         scale, the stored bounds), the order's or table's indices, 0..1 (InvertedBool), 0..kMaxCombinedSync or the
///         row's own user range within it (CombinedSync), the row's range ×100 (TransposeCents), kPhaseFreeMenu to
///         kMaxPhaseDegrees (PhaseDegrees), 0..kMaxMenuSteps (Standard, Unsigned, Fiftieths), ±kMaxPanSteps (Pan) or
///         0..kMaxKnobPosition (KnobPosition).
[[nodiscard]] constexpr std::pair<int32_t, int32_t> menu_range(const SettingInfo& row) {
	const DisplayMapping& mapping = mapping_of(row);
	const auto last_index = [](std::size_t size) {
		return std::pair<int32_t, int32_t>{0, static_cast<int32_t>(size) - 1};
	};
	switch (mapping.kind) {
	case DisplayMappingKind::Linear:
	case DisplayMappingKind::ClampHigh:
	case DisplayMappingKind::FloatFraction:
		break;
	case DisplayMappingKind::ChoiceOrder:
		return last_index(mapping.order.size());
	case DisplayMappingKind::InvertedBool:
		return {0, 1};
	case DisplayMappingKind::CombinedSync:
		if (row.user.identity()) {
			return {0, kMaxCombinedSync};
		}
		return {std::max(row.user.user_min, 0), std::min(row.user.user_max, kMaxCombinedSync)};
	case DisplayMappingKind::TransposeCents:
		return {row.min * 100, row.max * 100};
	case DisplayMappingKind::PhaseDegrees:
		return {kPhaseFreeMenu, kMaxPhaseDegrees};
	case DisplayMappingKind::Table:
		return last_index(mapping.table.size());
	case DisplayMappingKind::Standard:
	case DisplayMappingKind::Unsigned:
	case DisplayMappingKind::Fiftieths:
		return {0, kMaxMenuSteps};
	case DisplayMappingKind::Pan:
		return {-kMaxPanSteps, kMaxPanSteps};
	case DisplayMappingKind::KnobPosition:
		return {0, kMaxKnobPosition};
	}
	std::pair<int32_t, int32_t> range =
	    row.user.identity() ? stored_bounds(row) : std::pair<int32_t, int32_t>{row.user.user_min, row.user.user_max};
	for (const SettingSentinel& sentinel : row.user.sentinels) {
		range = {std::min(range.first, sentinel.user), std::max(range.second, sentinel.user)};
	}
	return range;
}

/// @brief What the row (and its partner) store for menu value @p menu, through the row's display mapping.
/// @param row  The setting's row.
/// @param menu The menu's value.
/// @return {stored, partner_stored}, the partner's 0 for a one-row kind; nullopt when @p menu is outside the menu's
///         range (menu_range).
[[nodiscard]] constexpr std::optional<std::pair<int32_t, int32_t>> from_menu(const SettingInfo& row, int32_t menu) {
	using Stored = std::pair<int32_t, int32_t>;
	const DisplayMapping& mapping = mapping_of(row);
	const auto index_within = [menu](std::size_t size) { return menu >= 0 && static_cast<std::size_t>(menu) < size; };
	switch (mapping.kind) {
	case DisplayMappingKind::Linear:
	case DisplayMappingKind::ClampHigh:
	case DisplayMappingKind::FloatFraction:
		break;
	case DisplayMappingKind::ChoiceOrder:
		if (!index_within(mapping.order.size())) {
			return std::nullopt;
		}
		return Stored{mapping.order[static_cast<std::size_t>(menu)], 0};
	case DisplayMappingKind::InvertedBool:
		if (menu != 0 && menu != 1) {
			return std::nullopt;
		}
		return Stored{1 - menu, 0};
	case DisplayMappingKind::CombinedSync: {
		// A row's own user range narrows its menu (the sidechain's offers off and the nine levels, with no triplet or
		// dotted).
		const auto [least, greatest] = menu_range(row);
		if (menu < least || menu > greatest) {
			return std::nullopt;
		}
		return combined_sync_stored(menu);
	}
	case DisplayMappingKind::TransposeCents:
		if (int64_t{menu} < int64_t{row.min} * 100 || int64_t{menu} > int64_t{row.max} * 100) {
			return std::nullopt;
		}
		return transpose_cents_stored(menu);
	case DisplayMappingKind::PhaseDegrees:
		if (menu < kPhaseFreeMenu || menu > kMaxPhaseDegrees) {
			return std::nullopt;
		}
		return Stored{phase_degrees_stored(menu), 0};
	case DisplayMappingKind::Table:
		if (!index_within(mapping.table.size())) {
			return std::nullopt;
		}
		return Stored{mapping.table[static_cast<std::size_t>(menu)] << mapping.table_shift, 0};
	case DisplayMappingKind::Standard:
	case DisplayMappingKind::Unsigned:
	case DisplayMappingKind::Pan:
	case DisplayMappingKind::Fiftieths:
	case DisplayMappingKind::KnobPosition: {
		const auto [least, greatest] = menu_range(row);
		if (menu < least || menu > greatest) {
			return std::nullopt;
		}
		int32_t stored = 0;
		switch (mapping.kind) {
		case DisplayMappingKind::Standard:
			stored = standard_stored(menu);
			break;
		case DisplayMappingKind::Unsigned:
			stored = unsigned_stored(menu);
			break;
		case DisplayMappingKind::Pan:
			stored = pan_stored(menu);
			break;
		case DisplayMappingKind::Fiftieths:
			stored = fiftieths_stored(menu);
			break;
		default: // KnobPosition: the only other kind that reaches here
			stored = knob_position_stored(menu, mapping.clamp_to);
			break;
		}
		return Stored{stored, 0};
	}
	}
	const std::optional<int32_t> stored = to_stored(row, menu);
	if (!stored) {
		return std::nullopt;
	}
	return Stored{*stored, 0};
}

/// @brief Whether @p row's display mapping is well formed against the table @p rows. It reads the one union member the
/// mapping's kind names, so a row that set another (or none) is not a constant expression and fails a static_assert
/// of it at compile time, where a device would read the wrong member.
/// @param rows The owner's table.
/// @param row  The row to check.
/// @return For ClampHigh: `clamp_to` within the row's menu range. For KnobPosition: `clamp_to` (what the top
///         step stores) within the row's stored bounds and at or above the step below it. For ChoiceOrder: a non-empty
///         order of values the row stores. For Table: a non-empty table. For CombinedSync and TransposeCents: a
///         partner that names a row of @p rows. True for the other kinds.
[[nodiscard]] constexpr bool mapping_is_valid(std::span<const SettingInfo> rows, const SettingInfo& row) {
	const DisplayMapping& mapping = mapping_of(row);
	switch (mapping.kind) {
	case DisplayMappingKind::ClampHigh: {
		const auto [least, greatest] = menu_range(row);
		const int32_t clamp = mapping.clamp_to;
		return clamp >= least && clamp <= greatest;
	}
	case DisplayMappingKind::KnobPosition: {
		// The top step stores clamp_to: a value the row holds, at or above the step below it, so the menu never falls.
		const auto [least, greatest] = stored_bounds(row);
		const int32_t below_top = knob_position_stored(kMaxKnobPosition - 1, mapping.clamp_to);
		return mapping.clamp_to >= least && mapping.clamp_to <= greatest && mapping.clamp_to >= below_top;
	}
	case DisplayMappingKind::ChoiceOrder:
		return !mapping.order.empty()
		       && std::ranges::all_of(mapping.order, [&](uint8_t value) { return stores_value(row, value); });
	case DisplayMappingKind::Table:
		return !mapping.table.empty();
	case DisplayMappingKind::CombinedSync:
	case DisplayMappingKind::TransposeCents:
		return find_setting(rows, mapping.partner) != nullptr;
	case DisplayMappingKind::Linear:
	case DisplayMappingKind::InvertedBool:
	case DisplayMappingKind::PhaseDegrees:
	case DisplayMappingKind::Standard:
	case DisplayMappingKind::Unsigned:
	case DisplayMappingKind::Pan:
	case DisplayMappingKind::Fiftieths:
	case DisplayMappingKind::FloatFraction:
		break;
	}
	return true;
}

/// @brief Whether every row of @p rows has a well formed display mapping (mapping_is_valid); for a static_assert per
/// table, beside conditions_are_valid.
/// @param rows The table.
/// @return True when all do.
[[nodiscard]] constexpr bool mappings_are_valid(std::span<const SettingInfo> rows) {
	return std::ranges::all_of(rows, [&](const SettingInfo& row) { return mapping_is_valid(rows, row); });
}

} // namespace deluge::plugin
