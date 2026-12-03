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

/// @brief The section an arrangement-only clip is in, and the section an empty instance remembers: no section's clip.
inline constexpr uint8_t kNoSection = 255;

/// @brief What the arranger is doing beyond showing the arrangement (legacy's `currentUIMode` for this view).
enum class Mode : uint8_t { NONE, HOLDING_INSTANCE, HOLDING_TRACK, ARMING_VIEW, STEM_EXPORT };

/// @brief The instance a main pad holds (`UI_MODE_HOLDING_ARRANGEMENT_ROW`).
struct HeldInstance {
	project::TrackId track{};
	project::InstanceId instance{};
	uint8_t x = 0;         ///< the column pressed (`xPressed`)
	uint8_t y = 0;         ///< the row it shows on now (`yPressedEffective`)
	uint8_t y_pressed = 0; ///< the row the finger is on (`yPressedActual`)
	uint32_t since_ms = 0;
	int32_t desired_length = 0; ///< what a resize asks for
	int32_t valid_scroll = 0;   ///< the scroll it last sat validly at
	bool valid = true;          ///< where a drag left it may land
	bool on_head = false;       ///< pressed on its head: a tap deletes
	bool release_acts = true;   ///< the release may still delete or enter (`actionOnDepress`)
};

/// @brief An audition pad held (`UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION`).
struct HeldTrack {
	uint8_t y = 0;
	std::optional<project::TrackId> track; ///< none for an empty row, whose new track is being acquired
	bool used = false;                     ///< a button or turn acted while held
};

/// @brief What the next new instance takes its clip from (`lastInteracted*`), and where playback switches in.
struct LastInteraction {
	std::optional<project::TrackId> track;
	std::optional<project::InstanceId> instance;
	std::optional<int32_t> pos; ///< none until an instance is touched; a time edit keeps none as none
	uint8_t section = 0;        ///< the touched instance's clip's section; `kNoSection` for an empty or white one
	/// Where a switch to the arrangement starts (`lastInteractedArrangementPos`): none until a main pad is pressed,
	/// which is the only time the playback reads it.
	std::optional<int32_t> arrangement_pos;
};

} // namespace deluge::ui::scenes::arranger
