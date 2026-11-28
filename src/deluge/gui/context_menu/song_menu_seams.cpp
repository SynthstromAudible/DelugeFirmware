#include "gui/context_menu/song_menu_seams.h"

namespace deluge::gui::context_menu::seams {

namespace {
SongMenuCalls g_calls{};
} // namespace

void set_song_menu_calls(const SongMenuCalls& calls) {
	g_calls = calls;
}

const SongMenuCalls& song_menu_calls() {
	return g_calls;
}

} // namespace deluge::gui::context_menu::seams
