#pragma once

/// @file
/// @brief The automation scene's shared vocabulary: the types its ports and its scene both speak.

#include "project/clip_address.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/root_views.h" // ShortcutPad

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::bind {

/// @brief The value shape of an automation lane, which decides its row table and where its bar starts.
enum class LaneShape : uint8_t {
	Unipolar,   ///< 0..128 display, a bar rising from the bottom row
	Bipolar,    ///< 0..128 display, a bar outward from the middle (64)
	CableDepth, ///< -128..128 display, a bar outward from the middle (0)
};

/// @brief Where a lane owner's params come from.
enum class ParamSource : uint8_t { Sound, KitRow, KitAffectEntire, Midi, Cv, AudioClip, Song };

/// @brief Whose lanes the scene edits, by model address.
struct LaneOwner {
	project::OwnerId owner{};
	project::OwnerPlugin plugin{project::OwnerPlugin::INSTRUMENT};
	std::optional<uint32_t> clip_id{}; ///< the clip whose override an instrument or drum owner's lane is
	ParamSource source = ParamSource::Sound;
	bool operator==(const LaneOwner&) const = default;
};

/// @brief What the overview shows on one shortcut pad.
enum class ShortcutMark : uint8_t {
	Absent,    ///< the pad names no param of this owner here
	Present,   ///< the owner has the pad's param, unautomated
	Automated, ///< the owner's lane for the pad's param holds automation
};

/// @brief The part of a timeline a lane is read over: the scroll and zoom of the view's navigation, in ticks, and its
///        triplets view.
struct LaneWindow {
	int32_t x_scroll = 0;        ///< the tick at the left edge of column 0
	uint32_t x_zoom = 0;         ///< ticks a column
	bool triplets_on = false;    ///< the triplets view, whose columns are a triplet's width
	uint32_t triplets_level = 0; ///< ticks in one of three triplets, in the triplets view
	bool operator==(const LaneWindow&) const = default;
};

/// @brief The ticks one automation node spans: a range's ends are written one node wide.
inline constexpr int32_t kNodeWidth = 3;

/// @brief The tick a column reads and writes with a single pad: its start plus half its @p width, its start alone when
///        the width is a node's. Past the clip's end the width is negative and the unsigned sum wraps, as the legacy
///        view's `getMiddlePosFromSquare` does.
/// @param start The tick at the column's left edge.
/// @param width The column's ticks, cut at the lane's end.
[[nodiscard]] constexpr int32_t column_middle(int32_t start, int32_t width) {
	const auto begin = static_cast<uint32_t>(start);
	const auto span = static_cast<uint32_t>(width);
	return static_cast<int32_t>(width != kNodeWidth ? begin + (span >> 1) : begin);
}

} // namespace deluge::ui::scenes::bind
