/// @file
/// @brief The preset load browser, opened as the load browser scene through the guest. See `gui/ui/load_browsers.h`.

#include "gui/ui/load_browsers.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "ui/scenes/preset_load/preset_load_scene.h"

namespace deluge::gui::ui {

namespace {

namespace pl = deluge::ui::scenes::preset_load;

/// @brief Open the load browser, its loader bound already: over the open guest, or in a new guest over the view.
bool open_browser() {
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	pl::preset_load_scene().open(ctx);
	const deluge::ui::shell::SceneId scene{.kind = pl::kPresetLoadSceneKind, .arg = 0};
	if (isUIOpen(&shellHostUI)) {
		const bool pushed = shellHostUI.shell().stack().push(scene);
		if (!pushed) {
			pl::preset_load_scene().cancel_open();
		}
		ShellRuntime::armTickSoon();
		return pushed;
	}
	shellHostUI.setInitialScene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the browser.
	display->cancelPopup();
	if (!openUI(&shellHostUI)) {
		pl::preset_load_scene().cancel_open();
		return false;
	}
	// Opened over the view with no editor: its close saves no settings and leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

} // namespace

bool openPresetLoadBrowser(OutputType type, Instrument& instrument, InstrumentClip* clip) {
	deluge::gui::shell_host::bind_preset_load_instrument(type, &instrument, clip);
	return open_browser();
}

bool openSynthToKitRowBrowser(Instrument& kit, InstrumentClip& clip, SoundDrum* drum, NoteRow& row, int32_t rowIndex) {
	deluge::gui::shell_host::bind_preset_load_kit_row(&kit, &clip, drum, &row, rowIndex);
	return open_browser();
}

} // namespace deluge::gui::ui
