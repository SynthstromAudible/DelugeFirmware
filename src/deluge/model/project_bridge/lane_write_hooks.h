#pragma once

namespace deluge::bridge {

/// @brief Connects the model's lane write path (project/lane_write_scope.h) to the app: the render tier's writes are
/// its working copies', and a lane write no undo step can hold breaks the history, which the next settle drops.
/// Called once at boot, before anything writes a lane.
void install_lane_write_hooks();

} // namespace deluge::bridge
