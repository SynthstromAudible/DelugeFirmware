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

/// @file
/// @brief Main's keys next does not read yet, kept through a load and a save so a file made on main loses nothing.
///
/// Each row names a key upstream main writes for a feature next has not ported. A reader copies the listed keys off
/// the element it reads into the owning record's Extras; the writer puts them back. A feature's port deletes its rows:
/// the guard spec (main_keys_guard_spec) fails while next reads or writes a key still listed.

#include "serialization/schema/extras.h"
#include "serialization/value.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace deluge::project {

/// @brief The element a main key sits on.
enum class MainKeyHome : uint8_t {
	Section,     ///< a `section` of the song's arrangement
	NoteRow,     ///< a clip's `noteRow`
	Sound,       ///< a `sound` element (a synth, a kit row)
	Oscillator,  ///< a sound's `osc1` / `osc2`
	Modulator,   ///< a sound's `modulator1` / `modulator2`
	SampleRange, ///< one `sampleRange` of an oscillator
	Drum,        ///< a kit row's sound, as a drum of its kit
	Effects,     ///< an effects owner's element (a sound, a kit, an audio clip, the song)
	Params,      ///< a param set: `defaultParams`, or a clip's own
};

/// @brief How a main key is held.
enum class MainKeyForm : uint8_t {
	Attribute, ///< a scalar; written as an attribute
	Element,   ///< a child element (a map or a list); written after next's own children
	ValueOf,   ///< a key next reads, with a value main added that next reads as a fallback
};

/// @brief One key main writes that next does not read yet.
struct MainKey {
	MainKeyHome home;
	std::string_view key;
	MainKeyForm form;
	uint16_t main_pr;            ///< the upstream pull request that added it
	bool positional;             ///< points at positions (notes, time, a range): dropped by the edit that moves them
	std::string_view main_value; ///< ValueOf only: the value main added, the one kept (any other is read as before)
};

/// The name a clip's own param set's main keys are kept under in its record's extras.
inline constexpr std::string_view kClipParamsKey = "params";

/// @brief Every main key next keeps. A port deletes its rows.
inline constexpr std::array kMainKeys{
    MainKey{.home = MainKeyHome::Section,
            .key = "colour",
            .form = MainKeyForm::Attribute,
            .main_pr = 5314,
            .positional = false},
    MainKey{.home = MainKeyHome::NoteRow,
            .key = "noteLocks",
            .form = MainKeyForm::Attribute,
            .main_pr = 5346,
            .positional = true},
    MainKey{.home = MainKeyHome::NoteRow,
            .key = "lockParams",
            .form = MainKeyForm::Attribute,
            .main_pr = 5346,
            .positional = true},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "loopCrossfadeMs",
            .form = MainKeyForm::Attribute,
            .main_pr = 5308,
            .positional = false},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "rrMode",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = false},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "roundRobinAlternates",
            .form = MainKeyForm::Element,
            .main_pr = 4996,
            .positional = true},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "velocityRangeMin",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = false},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "velocityRangeMax",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = false},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "variantVolume",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = false},
    MainKey{.home = MainKeyHome::Oscillator,
            .key = "loopMode",
            .form = MainKeyForm::ValueOf,
            .main_pr = 5309,
            .positional = false,
            .main_value = "4"},
    MainKey{.home = MainKeyHome::SampleRange,
            .key = "velocityRangeMin",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = true},
    MainKey{.home = MainKeyHome::SampleRange,
            .key = "velocityRangeMax",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = true},
    MainKey{.home = MainKeyHome::SampleRange,
            .key = "variantVolume",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = true},
    MainKey{.home = MainKeyHome::SampleRange,
            .key = "rrMode",
            .form = MainKeyForm::Attribute,
            .main_pr = 4996,
            .positional = true},
    MainKey{.home = MainKeyHome::SampleRange,
            .key = "roundRobinAlternates",
            .form = MainKeyForm::Element,
            .main_pr = 4996,
            .positional = true},
    MainKey{.home = MainKeyHome::Modulator,
            .key = "warp",
            .form = MainKeyForm::Attribute,
            .main_pr = 5396,
            .positional = false},
    MainKey{.home = MainKeyHome::Modulator,
            .key = "ratio",
            .form = MainKeyForm::Attribute,
            .main_pr = 5396,
            .positional = false},
    MainKey{.home = MainKeyHome::Sound,
            .key = "mode",
            .form = MainKeyForm::ValueOf,
            .main_pr = 5396,
            .positional = false,
            .main_value = "va"},
    MainKey{.home = MainKeyHome::Sound,
            .key = "lpfMode",
            .form = MainKeyForm::ValueOf,
            .main_pr = 5405,
            .positional = false,
            .main_value = "LPG"},
    MainKey{.home = MainKeyHome::Effects,
            .key = "distortionMode",
            .form = MainKeyForm::Attribute,
            .main_pr = 5448,
            .positional = false},
    MainKey{.home = MainKeyHome::Effects,
            .key = "modFXType",
            .form = MainKeyForm::ValueOf,
            .main_pr = 5449,
            .positional = false,
            .main_value = "trio"},
    MainKey{.home = MainKeyHome::Drum,
            .key = "chokeGroup",
            .form = MainKeyForm::Attribute,
            .main_pr = 4950,
            .positional = false},
    MainKey{.home = MainKeyHome::Params,
            .key = "saturation",
            .form = MainKeyForm::Attribute,
            .main_pr = 5448,
            .positional = true},
};

/// @brief Keep the Attribute and Element keys listed for @p home that @p element holds, in file order.
/// @param element The element as read (a map; anything else keeps nothing).
/// @param home    The element's kind.
/// @param into    The owning record's kept keys.
void keep_main_keys(const serialization::Value& element, MainKeyHome home, serialization::schema::Extras& into);

/// @brief Write the kept keys of @p home back: scalars into @p attributes, maps and lists into @p body. A key the
/// piece already holds is the firmware's and is left as it is.
/// @param kept       The owning record's kept keys.
/// @param home       The element's kind.
/// @param attributes The element's attribute piece.
/// @param body       The element's child piece (may be @p attributes for an element written as one map).
void write_main_keys(const serialization::schema::Extras& kept, MainKeyHome home, serialization::Value& attributes,
                     serialization::Value& body);

/// @brief Keep @p element's listed keys as one map at @p at in @p into (an oscillator's keys under `osc1`, say), so a
/// record holding several such elements keeps each apart. Keeps nothing when the element holds none.
/// @param element The element as read.
/// @param home    The element's kind.
/// @param at      The name to keep them under.
/// @param into    The owning record's kept keys.
void keep_main_keys_at(const serialization::Value& element, MainKeyHome home, std::string_view at,
                       serialization::schema::Extras& into);

/// @brief Write the keys kept at @p at back, as write_main_keys does.
/// @param kept       The owning record's kept keys.
/// @param home       The element's kind.
/// @param at         The name they were kept under.
/// @param attributes The element's attribute piece.
/// @param body       The element's child piece.
void write_main_keys_at(const serialization::schema::Extras& kept, MainKeyHome home, std::string_view at,
                        serialization::Value& attributes, serialization::Value& body);

/// @brief For a key next reads: keep main's text when it differs from @p fallback_text, the text next writes for the
/// state its read produced (main's value was one next does not know).
/// @param key           The key.
/// @param element       The element as read.
/// @param fallback_text What next's writer emits for the state the read produced.
/// @param into          The owning record's kept keys.
void keep_main_value(std::string_view key, const serialization::Value& element, std::string_view fallback_text,
                     serialization::schema::Extras& into);

/// @brief Whether @p text is the value main added to @p home's @p key (a ValueOf row): the one value of it next keeps.
/// Any other value next does not recognise (an older firmware's garbage) is read as next's fallback and written as it,
/// as before.
/// @param home Whose key.
/// @param key  The key.
/// @param text The value as the file holds it.
/// @return true for main's value.
[[nodiscard]] bool is_main_value(MainKeyHome home, std::string_view key, std::string_view text);

/// @brief The text to show or compare for @p key: main's kept text while @p written_text is still the fallback it was
/// read as, else @p written_text.
/// @param kept         The owning record's kept keys.
/// @param key          The key.
/// @param written_text What next's writer emits for the state now.
/// @return The text.
[[nodiscard]] std::string_view main_value_or(const serialization::schema::Extras& kept, std::string_view key,
                                             std::string_view written_text);

/// @brief The text to write for @p key: main's kept text while @p written_text is still the fallback it was read as;
/// otherwise the user changed the setting, so the kept text is forgotten and @p written_text is written from now on.
/// @param kept         The owning record's kept keys.
/// @param key          The key.
/// @param written_text What next's writer emits for the state now.
/// @return The text to write.
[[nodiscard]] std::string write_main_value(serialization::schema::Extras& kept, std::string_view key,
                                           std::string_view written_text);

/// @brief Forget @p home's positional keys: what they point at has moved.
/// @param kept The owning record's kept keys.
/// @param home The element's kind.
void drop_positional(serialization::schema::Extras& kept, MainKeyHome home);

/// @brief Forget the positional keys of @p home kept under @p at (a nested set, as keep_main_keys_at keeps them),
/// and @p at itself when nothing else is left there.
/// @param kept The record's kept keys.
/// @param home Whose rows.
/// @param at   The name the set's keys are kept under.
void drop_positional_at(serialization::schema::Extras& kept, MainKeyHome home, std::string_view at);

/// @brief Keep a sound element's main keys: its effects keys, its default params' (under "defaultParams"), and those on
/// its oscillators, their sample ranges (each under its top note as written, so a range that moves or goes takes them
/// with it) and its modulators.
/// @param sound The sound element as read.
/// @param into  The sound's kept keys.
void keep_sound_keys(const serialization::Value& sound, serialization::schema::Extras& into);

/// @brief Write a sound's kept keys back into the instrument's body piece (osc1, osc2, modulator1, modulator2): each
/// oscillator's and modulator's, and each range's on the range written with the same top note.
/// @param kept The sound's kept keys.
/// @param body The body piece (project-free: the classic codec's SoundPieces::body).
void write_sound_keys(const serialization::schema::Extras& kept, serialization::Value& body);

} // namespace deluge::project
