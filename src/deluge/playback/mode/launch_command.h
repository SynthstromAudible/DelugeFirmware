#pragma once

#include "project/topology/ids.h"

#include <cstdint>

namespace deluge::playback {

/// @brief A launch gesture's command to the engine, naming its clip by id: only the engine changes a clip's launch
///        state. The session applies it (`Session::apply`); every launch, solo, record-arm and disarm from outside the
///        engine comes as one.
struct LaunchCommand {
	/// @brief What the command does to its clip.
	enum class Kind : uint8_t {
		TOGGLE,         ///< Launch the clip if stopped, stop it if playing (as the clip's pad does).
		SOLO,           ///< Solo the clip, or unsolo it if soloing.
		SET_RECORD_ARM, ///< Arm the clip for recording, or disarm it (@ref armed).
		DISARM,         ///< Cancel the clip's pending launch or stop.
	};
	Kind kind;
	project::ClipId clip;       ///< The clip.
	bool immediate = false;     ///< TOGGLE, SOLO: now, not at the next launch event.
	bool armed = false;         ///< SET_RECORD_ARM: whether the clip is armed for recording.
	int32_t button_latency = 0; ///< TOGGLE, SOLO: how late the press reached the engine, in samples.
};

} // namespace deluge::playback
