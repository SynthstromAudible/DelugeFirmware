#include "util/played_automation.h"
#include "base/notify/dirty_set.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/played_automation.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "project/owner_key.h"
#include "project/param_notices.h"
#include "ui/scenes/bind/ports/played_automation.h"
#include "util/sound_menu_open.h"

namespace deluge::gui::ui {

void notify_param_automation(const project::OwnerKey& owner, bool update_mod_levels) {
	if (project::post_param_automation(owner, soundMenuOwner(), update_mod_levels)) {
		base::notify::raise(base::notify::Dirty::PlayedAutomation);
	}
}

} // namespace deluge::gui::ui

namespace deluge::gui::shell_host {
namespace {

/// What played automation moved, shown over the legacy roots and the guest's menu.
class HostPlayedAutomation final : public deluge::ui::scenes::bind::PlayedAutomation {
public:
	[[nodiscard]] bool sound_menu_open() const override { return gui::ui::soundMenuOpen(); }
	void show(bool mod_levels) override {
		if ((automation_is(getCurrentUI()) || automation_is(getRootUI())) && automation_in_automation_editor()) {
			automation_redraw_screen();
		}
		else if (mod_levels) {
			gui::ui::root_knobs::refresh_indicators();
		}
		// The open menu may show the value the automation, a gold knob or a MIDI CC just moved.
		gui::ui::readSoundMenuValueAgain();
	}
};

} // namespace

deluge::ui::scenes::bind::PlayedAutomation& played_automation() {
	static constinit HostPlayedAutomation host;
	return host;
}

} // namespace deluge::gui::shell_host
