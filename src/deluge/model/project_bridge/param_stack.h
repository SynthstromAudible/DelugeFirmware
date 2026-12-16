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
/// @brief An address's engine param as a lane target: the resolver from a ParamAddress to its LaneTarget.
///
/// The one place on the param path where a ParamAddress becomes a LaneTarget, walking owner, set holder, summary,
/// collection and AutoParam with no stack built. Engine code that still takes a stack makes one from the target
/// (`stack_of`, `owner_stack_of`); the resolver's own counted builds are listed in docs/dev/params.md.

#include "model/lane_owner.h"
#include "model/project_bridge/lane_target.h"
#include "plugin/types/param_kind.h"
#include "project/param_address.h"
#include "ui/controls/knob_focus.h"

#include <array>
#include <cstdint>
#include <optional>

class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class PatchCableSet;
class MIDIParamCollection;
class Clip;
class NoteRow;
class Song;
namespace deluge::instruments::classic {
enum class Polarity : uint8_t;
}

namespace deluge::bridge {

/// @brief The lane @p address names in @p song: the clip by id, the output or drum by id, the drum's note row in that
/// clip, the collection the id is in, and the param by its runtime index. Use it at once.
///
/// An engine param of a synth or a sound drum (INSTRUMENT or DRUM, with its clip; a cable's depth too), of a kit's own
/// effects (INSTRUMENT, with its clip), of an audio clip (CLIP) or of the song (SONG); a MIDI clip's CC lane (CLIP,
/// MIDI_CC); an expression lane of a MIDI clip or a sound. An INSTRUMENT or DRUM owner without a clip names nothing
/// here, and nothing is created: a cable or a lane the owner does not hold yet is not found.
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

/// @brief The lane a write of @p address lands in, making what it turns: a cable (with its source's default
/// polarity), a MIDI CC lane, an expression lane. While the arrangement records the clip, the write lands in its take,
/// which is made once (the clip cloned) and @p address is moved to it. An INSTRUMENT or DRUM owner with no clip id
/// names its backed-up params, which an arranger row edits. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address; on return, the address the write lands at.
/// @return The lane, or none where @p song holds no such owner or the param cannot be made.
[[nodiscard]] std::optional<LaneTarget> lane_for_write(::Song& song, project::ParamAddress& address);

/// @brief The lane naming exactly what @p address names: the clip by id, never following the take the arrangement
/// records it into; an INSTRUMENT or DRUM owner with no clip id, its backed-up params. A MIDI CC or expression lane is
/// made where missing; a cable is not. An undo record's revert and an Edit built from a lane's own address resolve
/// this way, so they reach the lane it named. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The lane, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<LaneTarget> lane_exact(::Song& song, const project::ParamAddress& address);

/// @brief The lane naming exactly what @p address names, as lane_exact finds it, with nothing made: a lane the owner
/// does not hold yet is not found. Use it at once.
[[nodiscard]] std::optional<LaneTarget> lane_exact_found(::Song& song, const project::ParamAddress& address);

/// @brief Whether @p address is an expression lane of an owner that keeps expression lanes but holds no expression
/// set yet, which a write's lane_exact makes. A pure read.
[[nodiscard]] bool expression_set_missing(::Song& song, const project::ParamAddress& address);

/// @brief The two bend ranges of an expression set: main, then finger level (BEND_RANGE_MAIN, BEND_RANGE_FINGER_LEVEL).
using BendRanges = std::array<uint8_t, 2>;

/// @brief What hold_expression_set found: whether the owner held a set before, and the bend ranges its set holds after
/// the call (zero for none).
struct ExpressionHold {
	bool before;
	BendRanges ranges;
};

/// @brief The expression set of @p address's owner made (@p held) or dropped (not @p held), for an expression lane of
/// an owner that keeps expression lanes. A set is dropped only while none of its lanes is automated and, given
/// @p made, its bend ranges are still those: the undo of the write that made it reverts its nodes first, and a range
/// set on the set since is no part of the write, so it keeps the set.
/// @param made The bend ranges the set held when the write made it, for a drop.
/// @return What the owner held before and its set's ranges after; none where @p address names no expression lane of
/// such an owner, or a set to make finds no room (nothing changed).
[[nodiscard]] std::optional<ExpressionHold> hold_expression_set(::Song& song, const project::ParamAddress& address,
                                                                bool held,
                                                                std::optional<BendRanges> made = std::nullopt);

/// @brief The model lane @p address names exactly in @p song (lane_exact_found's), or null where the owner holds no
/// such lane. Use it at once.
[[nodiscard]] project::DocAutoParam* doc_at(::Song& song, const project::ParamAddress& address);

/// @brief Whether the lane @p address names exactly in @p song holds automation; a missing lane does not. A pure read
/// (a cable's excepted, read through doc_of): it marks no lane changed and relocates no owner.
[[nodiscard]] bool automated_at(::Song& song, const project::ParamAddress& address);

/// @brief Whether the bend (expression lane 0) of @p owner's lanes in @p clip, on @p row where given, is automated:
/// read by the address the owner has there; an owner with no address has none.
[[nodiscard]] bool bend_automated_in(::Song& song, ::Clip& clip, LaneOwner owner, ::NoteRow* row = nullptr);

/// @brief The lane a read of @p address shows: the clip's take while the arrangement records it, and an INSTRUMENT or
/// DRUM owner with no clip id's backed-up params; else as lane_at. Nothing is made, the take included. Use it at
/// once.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The lane, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<LaneTarget> lane_following_take(::Song& song, const project::ParamAddress& address);

/// @brief The sound @p owner names exactly (a synth or a sound drum, in its clip by id, or its backed-up params with no
/// clip id): a lane with its owner (always a Sound), clip, row and param manager, and no collection or param. Use it at
/// once.
/// @param song  The song holding the sound.
/// @param owner The sound, as an address with no param.
/// @return The sound's lane, or none where the owner does not resolve or is not a sound.
[[nodiscard]] std::optional<LaneTarget> sound_lane_exact(::Song& song, const project::ParamAddress& owner);

/// @brief A sound's cable set with its sound and manager, as cable work that follows the model needs them.
struct SoundCables {
	::Sound* sound;
	::ParamManager* manager;
	::PatchCableSet* set;
};

/// @brief The cable set of the sound @p owner names exactly (as sound_lane_exact resolves it). Use it at once.
/// @return The sound's cables, or none where the owner does not resolve, is not a sound or has no cable set.
[[nodiscard]] std::optional<SoundCables> sound_cables_at(::Song& song, const project::ParamAddress& owner);

/// @brief A MIDI clip's CC collection, with the clip as the owner whose model slot it reads.
struct MidiCcs {
	::MIDIParamCollection* collection;
	/// The clip (a CLIP owner): a track's address resolves to its active clip's.
	project::ParamAddress clip;
};

/// @brief The CC collection of the MIDI clip @p owner names: a clip by id, or a MIDI track's active clip. Use it at
/// once.
/// @return The collection and its clip, or none where @p owner resolves to no MIDI clip holding one.
[[nodiscard]] std::optional<MidiCcs> midi_ccs_at(::Song& song, const project::ParamAddress& owner);

/// @brief The cable at @p address, in its clip (as lane_at finds it), made with @p polarity where the sound has no such
/// cable (the polarity change recorded into the open Action). Use it at once.
/// @param song     The song holding the sound.
/// @param address  The cable's depth address.
/// @param polarity The polarity a new cable takes; an existing cable keeps its own.
/// @return The cable's lane, or none where the sound does not resolve or its cable set is full.
[[nodiscard]] std::optional<LaneTarget> cable_lane_at(::Song& song, const project::ParamAddress& address,
                                                      instruments::classic::Polarity polarity);

/// @brief The clip a write to @p output's active clip lands in: the take the arrangement records it into, made on the
/// first call (the clip cloned) and found by later ones; else the active clip itself.
///
/// @param song      The song holding the output.
/// @param output_id The output's id.
/// @return The clip's id, or nullopt where the song holds no such output or it has no active clip.
[[nodiscard]] std::optional<uint32_t> takeFor(::Song& song, uint32_t output_id);

/// @brief A param as the views show it: its collection's kind and its runtime id.
struct ParamLane {
	plugin::ParamKind kind;
	int32_t id;
};

/// @brief The param a read of @p address shows (lane_following_take's), as the views name it: what a view that
/// shows a param refreshes for a write to it.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @return The param's kind and id, or none where @p song holds no such owner or param.
[[nodiscard]] std::optional<ParamLane> paramLaneFollowingTake(::Song& song, const project::ParamAddress& address);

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

/// @brief Which owners a grab takes.
enum class GrabFrom : uint8_t {
	/// Only an owner holding its main params, as `View::setModRegion` grabs.
	MAIN_PARAMS,
	/// Any owner holding a param collection (a CV clip's expression set alone), as the automation view's
	/// `updateAutomationModPosition` grabs.
	ANY_PARAMS,
};

/// @brief Set @p owner's params in its clip (its take while the arrangement records it) to their automated values at
/// @p pos, as a held pad grabs them, where it holds the params @p from asks for. An owner with no clip (an arranger
/// row) grabs nothing.
/// @param song  The song holding the owner.
/// @param owner The owner, as an address with no param.
/// @param pos   The position in the clip, in ticks.
/// @param from  Which owners grab.
/// @return Whether the owner resolved.
bool grabRegionAt(::Song& song, const project::ParamAddress& owner, uint32_t pos,
                  GrabFrom from = GrabFrom::MAIN_PARAMS);

/// @brief The owner lane the gold knobs of @p focus move (no param): the song's, a synth's or a kit row's (with its
/// note row), a kit's or an audio track's, a MIDI track's; in the clip the focus names, following the take the
/// arrangement records it into without making one; with no clip, an arranger row's backed-up params (a MIDI track's
/// own param manager). Nothing is made, and no stack is built.
/// @param song  The song the focus is in.
/// @param focus What the knobs point at.
/// @return The owner lane, or none for no focus (a CV track's included) or an owner @p song does not hold. Its
///         `address` is the owner's (no param), as `owner_lane_at` gives: a caller that fills in a param asks the
///         param's address of `edits::addressFor`, not of `address_of`, which trusts the field.
[[nodiscard]] std::optional<LaneTarget> knobLaneAt(::Song& song, const ui::controls::KnobFocus& focus);

} // namespace deluge::bridge
