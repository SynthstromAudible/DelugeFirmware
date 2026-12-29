#pragma once

/// @file
/// @brief The song's VU meter on the host's state (`deluge/ports/vu_meter.cpp`).

#include "ui/scenes/bind/ports/vu_meter.h"

namespace deluge::ports {

/// @brief The meter as the host keeps it: the bind port, and whether it was drawn at the last frame, which the knobs'
///        mode buttons and focus changes read to draw the sidebar again.
class HostVuMeter : public deluge::ui::scenes::bind::VuMeter {
public:
	/// @return Whether the meter was drawn at the last frame of the view it is over.
	[[nodiscard]] virtual bool drawn() const = 0;
};

/// @brief The song's VU meter.
[[nodiscard]] HostVuMeter& vu_meter();

} // namespace deluge::ports
