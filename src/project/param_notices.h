#pragma once

#include "project/owner_plugin.h"

#include <cstdint>
#include <optional>

namespace deluge::project {

/// @brief A param MIDI follow wrote: what the UI shows in its value popup.
struct FollowedWrite {
	/// The param written, as the popup names it.
	PluginParam param;
	/// Its knob position after the write, in the knobs' signed range (-64 to 64).
	int32_t knob_pos = 0;
};

/// @brief [interaction] Post the latest followed write, replacing any not yet taken. The caller raises
///        `Dirty::ParamAutomation` so the UI takes it. COOP-WRITE: one producer at a time, and the post and the take
///        never overlap, as cooperative scheduling serialises them; under preemption the copy could tear.
void post_followed_write(const FollowedWrite& write);

/// @brief [task] Take the latest followed write, once.
[[nodiscard]] std::optional<FollowedWrite> take_followed_write();

} // namespace deluge::project
