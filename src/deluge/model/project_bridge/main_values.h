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

#include "instruments/classic/codec.h"
#include "serialization/schema/extras.h"
#include "serialization/value.h"
#include <string_view>

/// @file
/// @brief Main's values of keys next reads with a fallback (project/main_keys.h's ValueOf rows): a sound's `mode`
/// and `lpfMode`, its oscillators' `loopMode`, and an effects owner's `modFXType`. The value main added (the table's
/// main_value) reads as next's fallback and is written back as main wrote it while next would still write the
/// fallback; once the user changes the setting the kept value is forgotten for good. Any other value is read and
/// written as before.

namespace deluge::bridge {

/// @brief Keep main's added values in a sound element: its mode, filter mode and mod FX type, and each
/// oscillator's repeat mode (kept as "osc1.loopMode", "osc2.loopMode").
/// @param sound The sound element as read.
/// @param into  The sound's kept keys.
void keepSoundMainValues(const serialization::Value& sound, serialization::schema::Extras& into);

/// @brief Write a sound's kept values into its pieces where next writes their fallback, forgetting each one next no
/// longer writes as its fallback.
/// @param kept   The sound's kept keys.
/// @param pieces The sound's pieces, as the classic codec encoded them.
void writeSoundMainValues(serialization::schema::Extras& kept, instruments::classic::SoundPieces& pieces);

/// @brief Keep main's added mod FX type of a host chain's element (a kit, an audio track, the song).
/// @param element The owner's element as read.
/// @param into    The owner's kept keys.
void keepChainMainValues(const serialization::Value& element, serialization::schema::Extras& into);

/// @brief Write a host chain's kept mod FX type into its effects attributes where next writes the fallback.
/// @param kept       The owner's kept keys.
/// @param attributes The effects attributes, as the effects codec encoded them.
void writeChainMainValues(serialization::schema::Extras& kept, serialization::Value& attributes);

/// @brief Forget main's kept value of the setting at @p path, which the user has just set: an edit made on next wins
/// for good, whatever it is set to afterwards.
/// @param kept The owner's kept keys (a sound's routing record, a host chain's effects binding).
/// @param path The setting's path ("mode", "lpfMode", "modFXType", "osc1/loopMode", …); any other is ignored.
void forgetMainValue(serialization::schema::Extras& kept, std::string_view path);

} // namespace deluge::bridge
