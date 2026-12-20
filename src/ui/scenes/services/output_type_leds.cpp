#include "ui/scenes/services/output_type_leds.h"

#include "project/track_kind.h"
#include "ui/scenes/bind/ports/indicators.h"

import std;

namespace deluge::ui::scenes::services {

bind::OutputTypeLeds output_type_leds(std::optional<project::TrackKind> type, std::optional<OutputTypeClip> clip) {
	bind::OutputTypeLeds out{};
	if (type != project::TrackKind::AUDIO) {
		out.blink = type;
	}
	if (clip && clip->instrument) {
		out.keyboard = clip->on_keyboard;
		out.scale = clip->in_scale_mode && !clip->kit;
		out.cross_screen = clip->wrap_editing;
	}
	return out;
}

} // namespace deluge::ui::scenes::services
