#include "ui/scenes/services/engine_pacing.h"

#include "ui/scenes/bind/ports/engine_view.h"

import std.compat;
import deluge.ui.widgets.core.repaint_gate;

namespace deluge::ui::scenes::services {

bool pace_engine_drawing(widgets::core::RepaintGate& gate, bind::EngineLive live, uint32_t& last_sequence,
                         uint32_t now_ms) {
	if (live.sounding) {
		gate.request_repaint_after(kEngineDrawingFrameMs, now_ms);
	}
	if (live.sequence == last_sequence) {
		return false;
	}
	last_sequence = live.sequence;
	return true;
}

} // namespace deluge::ui::scenes::services
