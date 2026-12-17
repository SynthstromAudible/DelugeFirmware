#pragma once

import std.compat;

namespace deluge::project {

/// @brief Which state of a lane's nodes the lane holds: every write of the nodes gives the lane a fresh id, and an undo
/// record that restores the nodes restores the id they had. A record left the lane at one id; it refuses when it finds
/// another, so a lane changed behind the history is a refused undo rather than a corrupt lane. Not saved.
enum class NodeStateId : uint32_t {};

/// @return An id no lane has held: a process-wide counter, never 0, never reused. Safe from any context.
[[nodiscard]] NodeStateId next_node_state() noexcept;

/// @brief Reports one write of a lane's nodes to the write-path check (defined in lane_write_scope.cpp).
void note_lane_write() noexcept;

} // namespace deluge::project
