#include "storage/load/song_browser_seams.h"

namespace deluge::gui::load::seams {
namespace {
SongBrowserCalls g_calls{};
} // namespace

void set_song_browser_calls(const SongBrowserCalls& calls) {
	g_calls = calls;
}

const SongBrowserCalls& song_browser_calls() {
	return g_calls;
}

} // namespace deluge::gui::load::seams
