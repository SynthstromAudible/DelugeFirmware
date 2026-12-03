#pragma once

/// @file
/// @brief How a written automation region joins the lane around it.

namespace deluge::project {

/// @brief How a written automation region joins its neighbours: by a ramp or by a step, on each side.
struct Interpolation {
	bool ramp_in = false;  ///< the node before the region ramps into it
	bool ramp_out = false; ///< the region ramps out to the node after it
	/// @brief Steps on both sides: every write that is not the editor's own.
	[[nodiscard]] static constexpr Interpolation step() { return {}; }
	/// @brief The editor's interpolation toggle, on both sides.
	[[nodiscard]] static constexpr Interpolation from_toggle(bool on) { return {.ramp_in = on, .ramp_out = on}; }
	bool operator==(const Interpolation&) const = default;
};

} // namespace deluge::project
