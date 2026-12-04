#pragma once

/// @file
/// @brief The arranger scene's kind and the state it keeps between events: what it is doing, the instance or track a
///        pad holds, and what the next new instance takes its clip from.

#include "project/topology/ids.h"
#include "ui/shell/scene.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::arranger {

inline constexpr shell::SceneKind kArrangerSceneKind =
    static_cast<shell::SceneKind>(static_cast<uint8_t>(shell::SceneKind::FirstApp) + 17);

/// @brief The section an arrangement-only clip is in, as an instance's facts give it: no section's clip.
inline constexpr uint8_t kNoSection = 255;

/// @brief What the arranger is doing beyond showing the arrangement: a hold, the record-arming view, a stem export, or
///        another control's hold or mode (LOAD or SAVE held, MIDI learn), under which the arranger's gestures wait.
enum class Mode : uint8_t { NONE, HOLDING_INSTANCE, HOLDING_TRACK, ARMING_VIEW, STEM_EXPORT, OTHER };

/// @brief The instance a main pad holds.
struct HeldInstance {
	project::TrackId track{};
	project::InstanceId instance{};
	uint8_t x = 0;         ///< the column pressed
	uint8_t y = 0;         ///< the row it shows on now (a drag across tracks moves it)
	uint8_t y_pressed = 0; ///< the row the finger is on
	uint32_t since_ms = 0;
	int32_t desired_length = 0; ///< what a resize asks for
	int32_t valid_scroll = 0;   ///< the scroll it last sat validly at
	bool valid = true;          ///< where a drag left it may land
	bool on_head = false;       ///< pressed on its head: a tap deletes
	bool release_acts = true;   ///< the release may still delete or enter: nothing else has used the press
	bool type_blinks = true;    ///< its track's type LED blinks: not for one handed over from the session
};

/// @brief A track's audition pad held.
struct HeldTrack {
	/// The row its track shows on: a new track made from a row past the tracks, or a track a turn of several detents
	/// moved, may show on another than the pad held, or off the screen (none).
	std::optional<uint8_t> y;
	uint8_t y_pressed = 0; ///< the pad held
	project::TrackId track{};
	project::TrackId named{}; ///< the track whose names the screen shows, until the next whole-screen render
	project::TrackId lit{};   ///< the track whose type LED blinks, likewise
};

/// @brief A new track made from an empty row's audition pad, acquiring its preset.
struct PendingTrack {
	int32_t place = 0;   ///< where it goes in the song's order
	int32_t row = 0;     ///< the row it shows on, at the row scroll of the press
	uint8_t pad_row = 0; ///< the audition pad pressed: the track is auditioned as it lands only while it is down
};

/// @brief What the next new instance takes its clip from, and where playback switches in.
struct LastInteraction {
	/// The touched instance's track, wherever the song's order puts it since: none until an instance is touched; one
	/// deleted since holds no instance.
	std::optional<project::TrackId> track;
	std::optional<project::InstanceId> instance;
	std::optional<int32_t> pos; ///< none until an instance is touched; a time edit keeps none as none
	/// The touched instance's clip's section: none for an empty or arrangement-only one. Section 0 until one is
	/// touched.
	std::optional<uint8_t> section = 0;
	/// Where a switch to the arrangement starts: the last main pad pressed's column start; none until one is pressed,
	/// which is the only time the playback reads it.
	std::optional<int32_t> arrangement_pos;
};

} // namespace deluge::ui::scenes::arranger
