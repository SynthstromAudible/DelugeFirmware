/// @file
/// @brief A scene opened through the guest over the view: the one way the hosts' browsers, menus and editors come up.

#include "ports/guest_scenes.h"
#include "app/composition.h"

#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "ui/shell/scene.h"
#include "util/notify.h"

namespace deluge::ports {

bool open_guest_scene(const deluge::ui::shell::SceneId& scene) {
	if (shellHostUI.isOpen()) {
		const bool pushed = deluge::app::legacy_app().shell().stack().push(scene);
		deluge::gui::ui::ShellRuntime::armTickSoon();
		return pushed;
	}
	shellHostUI.setInitialScene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the scene.
	deluge::base::notify::notice_cancel_popup();
	if (!deluge::gui::ui::openGuest()) {
		return false;
	}
	// Opened over the view with no editor: its close saves no settings and leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

} // namespace deluge::ports
