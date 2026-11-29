/// @file
/// @brief The song browsers, opened as scenes through the guest. See `gui/ui/song_browsers.h`.

#include "gui/ui/song_browsers.h"

#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "hid/led/pad_leds.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/scenes/song_load/song_load_scene.h"

#include <cstring>
#include <utility>

namespace deluge::gui::ui {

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
	if (isUIOpen(&shellHostUI)) {
		const bool pushed = shellHostUI.shell().stack().push(scene);
		ShellRuntime::armTickSoon();
		return pushed;
	}
	shellHostUI.setInitialScene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the browser.
	display->cancelPopup();
	if (!openUI(&shellHostUI)) {
		return false;
	}
	// Opened over the view with no editor: its close saves no settings and leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

bool songLoadBrowserIsUp() {
	return deluge::ui::scenes::song_load::song_load_scene().is_open();
}

} // namespace deluge::gui::ui
