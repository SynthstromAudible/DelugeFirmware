#include "ui/scenes/services/song_readouts.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::services {

ReadoutPlace place_of(const shell::Scene& top, shell::SongReadout what, const ReadoutHost& host) {
	return host.root_current && !host.permanent_popup && top.draws_song_readout(what) ? ReadoutPlace::Screen
	                                                                                  : ReadoutPlace::Popup;
}

std::string tempo_popup_text(std::string_view number) {
	std::string text = "Tempo: ";
	text += number;
	return text;
}

} // namespace deluge::ui::scenes::services
