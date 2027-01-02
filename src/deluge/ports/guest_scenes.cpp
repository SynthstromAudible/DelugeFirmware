/// @file
/// @brief A scene opened through the guest over the view: the one way the hosts' browsers, menus and editors come up.

#include "ports/guest_scenes.h"
#include "app/composition.h"

#include "app/guest.h"
#include "app/hosts.h"
#include "app/ui_host.h"
#include "util/notify.h"
import deluge.ui.shell.scene;

namespace deluge::ports {

bool open_guest_scene(const deluge::ui::shell::SceneId& scene) {
	if (deluge::app::guest().is_open()) {
		const bool pushed = deluge::app::application().shell().stack().push(scene);
		deluge::app::arm_tick_soon();
		return pushed;
	}
	deluge::app::guest().set_initial_scene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the scene.
	deluge::base::notify::notice_cancel_popup();
	if (!deluge::app::open_guest()) {
		return false;
	}
	// Opened over the view with no editor: its close saves no settings and leaves the UI mode alone.
	deluge::app::guest().mark_visit_without_editor();
	return true;
}

} // namespace deluge::ports
