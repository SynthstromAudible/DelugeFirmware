#pragma once

/// @file
/// @brief An owner's lanes by address: the walk a clip-wide edit makes over the lanes it covers, the lane an address
///        names, and the engine's follow-up around an edit of them.

#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_layers.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace deluge::bridge {
struct LaneTarget;
} // namespace deluge::bridge

class Clip;
class InstrumentClip;
class NoteRow;
class ParamManager;
class Song;

namespace deluge::project {
struct DocAutoParam;
} // namespace deluge::project

namespace deluge::edits {

/// @brief An owner a clip-wide edit covers, and the length its lanes wrap at (a row's own length where it has one).
struct LaneOwnerSpan {
	project::OwnerKey key;
	int32_t length{0};
};

/// @brief What for_each_lane() calls with each lane: its address and the lane.
using LaneVisit = std::function<void(const project::ParamAddress&, project::DocAutoParam&)>;

/// @brief Calls @p visit with every lane of @p owner's sets, in a stable order: the engine blocks, the expression set,
///        the arp set, the cable depths, the MIDI CCs. A melodic row's lanes (a NOTE_ROW owner) are its MPE set's.
void for_each_lane(::Song& song, const project::OwnerKey& owner, const LaneVisit& visit);

/// @brief The owners a clip-wide edit of @p clip covers: the clip's own set, then each row's (a kit row's drum, a
///        melodic row's MPE set where it has one).
[[nodiscard]] std::vector<LaneOwnerSpan> clip_wide_owners(::Song& song, ::Clip& clip);

/// @brief The owner of @p clip's own lanes, wrapping at its length; none where its output holds no set for it.
[[nodiscard]] std::optional<LaneOwnerSpan> clip_owner(::Song& song, ::Clip& clip);

/// @brief The owner of @p row's lanes in @p clip, or none where the row holds none.
[[nodiscard]] std::optional<LaneOwnerSpan> row_owner(::Song& song, ::InstrumentClip& clip, ::NoteRow& row);

/// @brief The lane @p address names, never made: the model's, or a melodic row's MPE lane; null where there is none.
[[nodiscard]] project::DocAutoParam* lane_at(::Song& song, const project::ParamAddress& address);

/// @brief The engine's lane @p address names, never made: as the AddressIndex finds it, else as the resolver finds a
///        melodic row's MPE lane; none where no set holds it.
[[nodiscard]] std::optional<bridge::LaneTarget> lane_target(::Song& song, const project::ParamAddress& address);

/// @brief What a lane plays against: its frame, and the value playing now.
struct LanePlay {
	project::LaneFrame frame;
	int32_t playing{0};
};

/// @brief The frame and the value playing of the lane @p address names: the engine's, through the set that plays it
///        (a melodic row's MPE set for a NOTE_ROW owner); the model's baseline and 0 where no set plays it.
[[nodiscard]] LanePlay lane_play(::Song& song, const project::ParamAddress& address);

/// @brief Ends the take of every set of @p owner the engine plays, before an edit of its lanes all at once.
void end_takes(::Song& song, const project::OwnerKey& owner);

/// @brief Marks every set of @p owner the engine plays changed, its automated flags found again, after an edit of its
///        lanes.
void mark_lanes_changed(::Song& song, const project::OwnerKey& owner);

} // namespace deluge::edits
