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
/// @brief A classic sound's node by schema: what it plays (its voicing, engine, LFOs, envelopes and effects) and what
/// it recalls of the engines and slots it does not play now. Its synth records are sources.h's.

#include "effects/schema/chain_node.h"
#include "instruments/classic/composed_state.h"
#include "instruments/classic/schema/sources.h"
#include "instruments/classic/sound_state.h"
#include "plugin/plugin.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

namespace deluge::instruments::classic::schema {
namespace detail {

inline constexpr sch::FieldDesc kLfoValue = sch::value_record(kLfoDesc);
inline constexpr sch::FieldDesc kEnvelopeValue = sch::value_record(kEnvelopeDesc);

inline constexpr std::array kComposedFields{
    sch::record<&ComposedState::voicing>("voicing", kVoicingDesc),
    sch::variant<&ComposedState::engine>("engine", kEngineKinds),
    sch::list<&ComposedState::instrument_lfos>("instrumentLfos", kLfoValue),
    sch::list<&ComposedState::voice_lfos>("voiceLfos", kLfoValue),
    sch::list<&ComposedState::envelopes>("envelopes", kEnvelopeValue),
    sch::record<&ComposedState::fx>("effects", effects::schema::kEffectStatesDesc),
};
inline constexpr sch::RecordDesc kComposedDesc = sch::closed_record<kComposedFields>("composed");

inline constexpr std::array kSlotMemoryFields{
    sch::optional<&SlotMemory::parked>("parked", kSlotValue),
    sch::record<&SlotMemory::playback>("playback", kPlaybackDesc),
    sch::list<&SlotMemory::ranges>("ranges", kRangeValue),
    sch::record<&SlotMemory::sample_pitch>("samplePitch", kPitchDesc),
};
inline constexpr sch::RecordDesc kSlotMemoryDesc = sch::closed_record<kSlotMemoryFields>("slotMemory");

inline constexpr sch::FieldDesc kSlotMemoryValue = sch::value_record(kSlotMemoryDesc);

inline constexpr std::array kRecallFields{
    sch::list<&Recall::slots>("slots", kSlotMemoryValue),
    sch::list<&Recall::modulators>("modulators", kPitchValue),
    setting<&Recall::modulator1_to_modulator0>(row("modulator2/toModulator1")),
    setting<&Recall::sync>(row("osc2/oscillatorSync")),
    sch::record<&Recall::dx7>("dx7", kDx7Desc),
};
inline constexpr sch::RecordDesc kRecallDesc = sch::closed_record<kRecallFields>("recall");

inline constexpr std::array kSoundFields{
    sch::record<&SoundState::plays>("plays", kComposedDesc),
    sch::record<&SoundState::recall>("recall", kRecallDesc),
};

} // namespace detail

/// @brief A classic sound's node entries: what it plays, then what it recalls.
inline constexpr serialization::schema::RecordDesc kSoundStateDesc =
    serialization::schema::closed_record<detail::kSoundFields>("sound");
inline constexpr serialization::schema::Schema<SoundState> kSoundStateSchema{&kSoundStateDesc};

/// @brief Write @p sound's entries.
/// @param sound   The sound.
/// @param out     Where to write them: a record.
/// @param context The song's codec context: sync levels are written relative to its tick magnitude.
void write_sound_node(const SoundState& sound, serialization::schema::Writer& out, const plugin::CodecContext& context);

/// @brief Read a node's entries onto @p onto: an entry the node does not hold keeps @p onto's value.
/// @param in      The reader, on the entries' record.
/// @param onto    The sound read onto (an owner's song defaults, for one).
/// @param context The song's codec context, which the read's sync levels are relative to.
/// @param walk    The walk, at the entries.
/// @return The sound, or why the entries could not be read and where.
[[nodiscard]] std::expected<SoundState, serialization::schema::LoadError>
read_sound_node(serialization::schema::Reader& in, SoundState onto, const plugin::CodecContext& context,
                serialization::schema::WalkContext& walk);

} // namespace deluge::instruments::classic::schema
