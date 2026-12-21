#pragma once

/// @file
/// @brief What a user's write to a lane does while the lane records automation.

import std.compat;

namespace deluge::project {

/// @brief What a user's write to a lane does while the lane's clip records automation: records the value, or, with
/// SHIFT held at the write, deletes the lane's automation and writes nothing. Whoever sends the write says which, as
/// only the sender knows what is held; every write names it, so none is taken for SHIFT up by default.
enum class WhileRecording : uint8_t {
	Record,           ///< the value is recorded into the lane
	DeleteAutomation, ///< the lane's automation is deleted and the value is not written
};

/// @brief The write of a user holding SHIFT or not.
/// @param shift_held Whether SHIFT is held (or latched) at the write.
[[nodiscard]] constexpr WhileRecording while_recording(bool shift_held) {
	return shift_held ? WhileRecording::DeleteAutomation : WhileRecording::Record;
}

} // namespace deluge::project
