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
/// @brief An address's engine param, as a lane target and as the engine's own stack names it.
///
/// The one place on the param path where a ParamAddress becomes a LaneTarget and, for engine code that takes one, a
/// ModelStack. The stack is to be retired: the Edits
/// that still need one (undo's pre-log, recording automation, the engine's projection of a write) take it from here,
/// below the Edit, so nothing above an Edit builds one.

#include "model/project_bridge/lane_target.h"
#include "plugin/types/param_kind.h"
#include "project/param_address.h"
#include "ui/controls/knob_focus.h"

#include <cstdint>
#include <optional>

class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class PatchCableSet;
class Song;
namespace deluge::instruments::classic {
enum class Polarity : uint8_t;
}

namespace deluge::bridge {

/// @brief The lane @p address names in @p song, resolved as paramStackAt resolves it. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The lane, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<LaneTarget> lane_at(::Song& song, const project::ParamAddress& address);

/// @brief [host] How many engine stacks the resolver (lane_at, owner_lane_at, lane_in, lane_for_write, lane_exact,
/// lane_following_take, sound_lane_exact, cable_lane_at and the reads over them) has built: a test reads it before and
/// after a resolve to see that it built none.
[[nodiscard]] uint32_t resolverStackBuilds();

/// @brief An owner as owner_lane_at finds it, held so its lanes resolve without finding it again
/// (players::AddressIndex):
///        its engine stack's parts (a lane with no collection or param) and how it holds its params.
struct OwnerLane {
	LaneTarget lane;
	uint8_t holder{};
};

/// @brief The owner @p address names in @p song, found as lane_exact finds it: as lane_at does, and an INSTRUMENT or
///        DRUM owner with no clip its held (backed-up) params, which lane_at does not find.
/// @return The owner, or none where @p song holds no such owner.
[[nodiscard]] std::optional<OwnerLane> owner_lane_at(::Song& song, const project::ParamAddress& address);

/// @brief The lane @p address names in @p owner (an owner_lane_at of the same owner), never made: as lane_at resolves
///        it where lane_at finds the owner. Use it at once.
/// @return The lane, or none where the owner holds no such param.
[[nodiscard]] std::optional<LaneTarget> lane_in(const OwnerLane& owner, const project::ParamAddress& address);

/// @brief The lane a write of @p address lands in, resolved and made as paramStackForWrite does. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address; on return, the address the write lands at.
/// @return The lane, or none where @p song holds no such owner or the param cannot be made.
[[nodiscard]] std::optional<LaneTarget> lane_for_write(::Song& song, project::ParamAddress& address);

/// @brief The lane naming exactly what @p address names, resolved as paramStackExact resolves it. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The lane, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<LaneTarget> lane_exact(::Song& song, const project::ParamAddress& address);

/// @brief The lane a read of @p address shows, resolved as paramStackFollowingTake resolves it. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The lane, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<LaneTarget> lane_following_take(::Song& song, const project::ParamAddress& address);

/// @brief The sound @p owner names exactly, as soundStackExact resolves it: a lane with its owner (always a Sound),
/// clip, row and param manager, and no collection or param. Use it at once.
/// @param song  The song holding the sound.
/// @param owner The sound, as an address with no param.
/// @return The sound's lane, or none where the owner does not resolve or is not a sound.
[[nodiscard]] std::optional<LaneTarget> sound_lane_exact(::Song& song, const project::ParamAddress& owner);

/// @brief The cable at @p address, made with @p polarity as cableStackAt makes it. Use it at once.
/// @param song     The song holding the sound.
/// @param address  The cable's depth address.
/// @param polarity The polarity a new cable takes; an existing cable keeps its own.
/// @return The cable's lane, or none where the sound does not resolve or its cable set is full.
[[nodiscard]] std::optional<LaneTarget> cable_lane_at(::Song& song, const project::ParamAddress& address,
                                                      instruments::classic::Polarity polarity);

/// @brief The engine stack naming @p address's AutoParam in @p song: the clip by id, the output or drum by id, the
/// drum's note row in that clip, the param collection the id is in, and the param by its runtime index.
///
/// An engine param of a synth or a sound drum (INSTRUMENT or DRUM, with its clip; a cable's depth too), of a kit's own
/// effects (INSTRUMENT, with its clip), of an audio clip (CLIP) or of the song (SONG); a MIDI clip's CC lane (CLIP,
/// MIDI_CC); an expression lane of a MIDI clip or a sound. An INSTRUMENT or DRUM owner without a clip names nothing
/// here, and nothing is created: a cable or a lane the owner does not hold yet is not found.
///
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @param memory  MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null where @p song holds no such owner or param.
[[nodiscard]] ::ModelStackWithAutoParam* paramStackAt(::Song& song, const project::ParamAddress& address, void* memory);

/// @brief The engine stack a write of @p address lands in, making what it turns: a cable (with its source's default
/// polarity), a MIDI CC lane, an expression lane. While the arrangement records the clip, the write lands in its take,
/// which is made once (the clip cloned) and @p address is moved to it. An INSTRUMENT or DRUM owner with no clip id
/// names its backed-up params, which an arranger row edits.
///
/// @param song    The song holding the owner.
/// @param address The param's address; on return, the address the write lands at.
/// @param memory  MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null where @p song holds no such owner or the param cannot be made.
[[nodiscard]] ::ModelStackWithAutoParam* paramStackForWrite(::Song& song, project::ParamAddress& address, void* memory);

/// @brief The clip a write to @p output's active clip lands in: the take the arrangement records it into, made on the
/// first call (the clip cloned) and found by later ones; else the active clip itself.
///
/// @param song      The song holding the output.
/// @param output_id The output's id.
/// @return The clip's id, or nullopt where the song holds no such output or it has no active clip.
[[nodiscard]] std::optional<uint32_t> takeFor(::Song& song, uint32_t output_id);

/// @brief The engine stack a read of @p address shows: the clip's take while the arrangement records it, and an
/// INSTRUMENT or DRUM owner with no clip id's backed-up params; else as paramStackAt. Nothing is made, the take
/// included.
///
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @param memory  MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null where @p song holds no such owner or param.
[[nodiscard]] ::ModelStackWithAutoParam* paramStackFollowingTake(::Song& song, const project::ParamAddress& address,
                                                                 void* memory);

/// @brief A param as the views show it: its collection's kind and its runtime id.
struct ParamLane {
	plugin::ParamKind kind;
	int32_t id;
};

/// @brief The param a read of @p address shows (paramStackFollowingTake's), as the views name it: what a view that
/// shows a param refreshes for a write to it.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The param's kind and id, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<ParamLane> paramLaneFollowingTake(::Song& song, const project::ParamAddress& address);

/// @brief The engine stack naming exactly what @p address names: the clip by id, never following the take the
/// arrangement records it into; an INSTRUMENT or DRUM owner with no clip id, its backed-up params. A MIDI CC or
/// expression lane is made where missing; a cable is not. An undo record's revert and an Edit built from a stack's own
/// address resolve this way, so they reach the lane the stack named.
///
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @param memory  MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null where @p song holds no such owner or param.
[[nodiscard]] ::ModelStackWithAutoParam* paramStackExact(::Song& song, const project::ParamAddress& address,
                                                         void* memory);

/// @brief The engine stack of the sound @p owner names exactly (a synth or a sound drum, in its clip by id, or its
/// backed-up params with no clip id), with no param; the id is not read.
/// @param song   The song holding the sound.
/// @param owner  The sound, as an address with no param.
/// @param memory MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null where the owner does not resolve or is not a sound.
[[nodiscard]] ::ModelStackWithThreeMainThings* soundStackExact(::Song& song, const project::ParamAddress& owner,
                                                               void* memory);

/// @brief @p address's value at @p pos in its clip (the take's while the arrangement records it), as automation reads
/// it; its current value at 0xFFFFFFFF.
/// @return The value, or none where @p song holds no such param.
[[nodiscard]] std::optional<int32_t> paramValueAt(::Song& song, const project::ParamAddress& address, uint32_t pos);

/// @brief Begin, or end, the stutter on @p owner's chain (a sound's, a kit's or audio clip's, the song's), in the clip
/// @p owner names (its take while the arrangement records it).
/// @param song  The song holding the owner.
/// @param owner The owner, as an address with no param.
/// @param begin Begin (true) or end the stutter.
/// @return Whether the owner resolved.
bool stutterAt(::Song& song, const project::ParamAddress& owner, bool begin);

/// @brief Set @p owner's params in its clip (its take while the arrangement records it) to their automated values at
/// @p pos, as a held pad grabs them, where it holds its main params. An owner with no clip (an arranger row) grabs
/// nothing.
/// @param song  The song holding the owner.
/// @param owner The owner, as an address with no param.
/// @param pos   The position in the clip, in ticks.
/// @return Whether the owner resolved.
bool grabRegionAt(::Song& song, const project::ParamAddress& owner, uint32_t pos);

/// @brief The engine stack naming the cable at @p address (a synth's or a sound drum's depth), made with @p polarity
/// where the sound does not hold it yet: the cable's record takes it, and the polarity change is recorded into the open
/// Action as a mod matrix edit.
/// @param song     The song holding the sound.
/// @param address  The cable's depth address.
/// @param polarity The polarity a new cable takes; an existing cable keeps its own.
/// @param memory   MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null where the sound does not resolve or its cable set is full.
[[nodiscard]] ::ModelStackWithAutoParam* cableStackAt(::Song& song, const project::ParamAddress& address,
                                                      instruments::classic::Polarity polarity, void* memory);

/// @brief The engine stack of the owner the gold knobs of @p focus move: the song's, a synth's or a kit row's (with its
/// note row), a kit's or an audio track's, a MIDI track's; in the clip the focus names, following the take the
/// arrangement records it into without making one; with no clip, an arranger row's backed-up params (a MIDI track's
/// own param manager). Nothing is made.
/// @param song   The song the focus is in.
/// @param focus  What the knobs point at.
/// @param memory MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack, or null for no focus (a CV track's included) or an owner @p song does not hold.
[[nodiscard]] ::ModelStackWithThreeMainThings* knobOwnerStackAt(::Song& song, const ui::controls::KnobFocus& focus,
                                                                void* memory);

/// @brief The patch cables of the sound @p owner names (a synth or a sound drum, with its clip; the id is not read).
/// @param song   The song holding the sound.
/// @param owner  The sound's address.
/// @param memory MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, the lookup's scratch.
/// @return The cable set, or null where the sound does not resolve or has none.
[[nodiscard]] ::PatchCableSet* cableSetAt(::Song& song, const project::ParamAddress& owner, void* memory);

} // namespace deluge::bridge
