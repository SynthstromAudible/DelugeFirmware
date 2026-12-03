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
	UNIPOLAR,    ///< 0..128 display, a bar rising from the bottom row
	BIPOLAR,     ///< 0..128 display, a bar outward from the middle (64)
	CABLE_DEPTH, ///< -128..128 display, a bar outward from the middle (0)
};

/// @brief Where a lane owner's params come from.
enum class ParamSource : uint8_t { SOUND, KIT_ROW, KIT_AFFECT_ENTIRE, MIDI, CV, AUDIO_CLIP, SONG };

/// @brief Whose lanes the scene edits, by model address.
struct LaneOwner {
	project::OwnerId owner{};
	project::OwnerPlugin plugin{project::OwnerPlugin::INSTRUMENT};
	std::optional<uint32_t> clip_id{}; ///< the clip whose override an instrument or drum owner's lane is
	ParamSource source = ParamSource::SOUND;
	bool operator==(const LaneOwner&) const = default;
};

/// @brief What the overview shows on one shortcut pad.
enum class ShortcutMark : uint8_t {
	ABSENT,    ///< the pad names no param of this owner here
	PRESENT,   ///< the owner has the pad's param, unautomated
	AUTOMATED, ///< the owner's lane for the pad's param holds automation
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

} // namespace deluge::ui::scenes::bind
