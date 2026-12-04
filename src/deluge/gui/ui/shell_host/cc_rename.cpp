/// @file
/// @brief The rename scene opened on a MIDI clip's CC label, from the automation view's param editor, through the
///        guest. See `open_cc_rename` in `shell_host.h`.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/rename/rename_scene.h"

#include <utility>

namespace deluge::gui::shell_host {

namespace {

/// @brief What `main`'s `openUI` does to the view's timers and LEDs on the way into a rename, whether it opens or not:
///        the view's own UI timer stopped, and the normal-rate LED blink restarted as `QwertyUI::opened`'s
///        `blinkLed(BACK)` restarts it -- lit now, its first flip after `kInitialFlashTime` -- for every LED blinking
///        at that rate (the CLIP LED among them). BACK itself is left alone: the editor's own LEDs blink it.
void restart_view_blinks() {
	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	indicator_leds::ledBlinkState[0] = true;
	(void)indicator_leds::updateBlinkingLedStates(0);
	uiTimerManager.setTimer(TimerName::LED_BLINK, kInitialFlashTime);
}

} // namespace

bool open_cc_rename(project::ClipAddress clip, std::optional<uint8_t> cc) {
	namespace rename = deluge::ui::scenes::rename;
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = host_ports();
	ctx.addresses.clip = clip;
	ctx.midi_cc = cc;
	restart_view_blinks();
	// A CC that cannot be renamed opens no editor. `main`'s `openUI` hands the view its focus back after the refusal,
	// which restarts the view's shortcut flashes and its LEDs.
	if (!rename::target(rename::TargetId::MidiCc).can(ctx)) {
		getCurrentUI()->focusRegained();
		return false;
	}
	rename::rename_scene().open(ctx);
	const deluge::ui::shell::SceneId scene{.kind = rename::kRenameSceneKind,
	                                       .arg = std::to_underlying(rename::TargetId::MidiCc)};
	if (isUIOpen(&shellHostUI)) {
		const bool pushed = shellHostUI.shell().stack().push(scene);
		ui::ShellRuntime::armTickSoon();
		return pushed;
	}
	shellHostUI.setInitialScene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the editor.
	if (display->hasPopup()) {
		display->cancelPopup();
	}
	if (!openUI(&shellHostUI)) {
		return false;
	}
	// Opened over the view with no editor: its close saves no settings and leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

} // namespace deluge::gui::shell_host
