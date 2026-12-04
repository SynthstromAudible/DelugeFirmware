/// @file
/// @brief The rename scene opened on a MIDI clip's CC label, from the automation view's param editor, through the
///        guest. See `open_cc_rename` in `shell_host.h`.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/rename/rename_scene.h"

#include <utility>

namespace deluge::gui::shell_host {

bool open_cc_rename(project::ClipAddress clip, std::optional<uint8_t> cc) {
	namespace rename = deluge::ui::scenes::rename;
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = host_ports();
	ctx.addresses.clip = clip;
	ctx.midi_cc = cc;
	// A CC that cannot be renamed opens nothing, and leaves the view as it is: `RenameUI::opened` refuses before it
	// draws.
	if (!rename::target(rename::TargetId::MidiCc).can(ctx)) {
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
