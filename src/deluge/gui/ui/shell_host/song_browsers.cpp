/// @file
/// @brief The song browsers, opened as scenes through the guest. See `gui/ui/song_browsers.h`.

#include "gui/ui/song_browsers.h"

#include "gui/ui/shell_host/guest_scenes.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "hid/led/pad_leds.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/scenes/song_load/song_load_scene.h"

#include "project/note_address.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/context.h"
#include <cstring>
#include <utility>

namespace deluge::gui::ui {

namespace {

/// @brief The browser @p browser named did not come up: it is not left looking open.
void cancelOpen(SongBrowser browser) {
	if (browser == SongBrowser::Load) {
		deluge::ui::scenes::song_load::song_load_scene().cancel_open();
	}
	else {
		deluge::ui::scenes::save::save_scene().cancel_open();
	}
}

} // namespace

bool openSongBrowser(SongBrowser browser) {
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	deluge::ui::shell::SceneId scene{};
	if (browser == SongBrowser::Load) {
		deluge::ui::scenes::song_load::song_load_scene().open(ctx);
		scene = {.kind = deluge::ui::scenes::song_load::kSongLoadSceneKind, .arg = 0};
	}
	else {
		// `SaveSongUI::opened`: what the pads show now, before the browser draws over them, is the preview the saved
		// song carries (`Song::writeToFile` writes the image store).
		std::memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
		deluge::ui::scenes::save::save_scene().open(ctx);
		scene = {.kind = deluge::ui::scenes::save::kSaveSceneKind,
		         .arg = std::to_underlying(deluge::ui::scenes::save::SaveTarget::Song)};
	}
	if (!deluge::gui::shell_host::open_guest_scene(scene)) {
		cancelOpen(browser);
		return false;
	}
	return true;
}

bool songLoadBrowserIsUp() {
	return deluge::ui::scenes::song_load::song_load_scene().is_open();
}

} // namespace deluge::gui::ui
