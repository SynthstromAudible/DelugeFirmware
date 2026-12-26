#include "ui/scenes/bind/ports/device_actions.h"
#include "deluge.h"
#include "gui/ui/shell_action_dispatch.h"
#include "hid/led/pad_timing.h"
#include "io/midi/midi_settings_app.h"
#include "model/settings/runtime_feature_settings.h"
#include "ports/device_actions.h"
#include "storage/flash_storage.h"
#include "ui/scenes/bind/ports/device_actions.h"

namespace deluge::ports {
namespace {

/// The device's own actions, each the legacy call it names.
class HostDeviceActions final : public deluge::ui::scenes::bind::DeviceActions {
public:
	void save_settings() override {
		// `View::endMIDILearn` (`origin/main:src/deluge/gui/views/view.cpp`) writes the settings file alone.
		FlashStorage::writeSettings();
	}
	// The resets are `ResetSettings::acceptCurrentOption`'s arms (`origin/main:src/deluge/gui/context_menu/
	// reset_settings.cpp`). The ones whose settings main reads live re-apply them, so the open guest and menu see them.
	void reset_settings() override {
		FlashStorage::factoryReset();
		// The flash settings held the learned commands: they go from every map.
		deluge::midi::settings::unlearn_all_commands();
		gui::ui::reapplyLiveSettingsAfterReset();
	}
	void reset_community_features() override {
		runtimeFeatureSettings.factoryReset();
		gui::ui::reapplyLiveSettingsAfterReset();
	}
	void reset_midi_follow() override { deluge::midi::settings::reset_follow(); }
	void reset_midi_devices() override { deluge::midi::settings::reset_devices(); }
	void factory_reset() override {
		Deluge::factoryReset();
		gui::ui::reapplyLiveSettingsAfterReset();
	}
	int32_t step_pad_dimmer(int8_t detents) override { return deluge::hid::pad_timing::step_dimmer(detents); }
	std::optional<int32_t> step_pad_refresh_time(int8_t delta) override {
		return deluge::hid::pad_timing::step_refresh_time(delta);
	}
};

} // namespace

deluge::ui::scenes::bind::DeviceActions& device_actions() {
	static HostDeviceActions actions;
	return actions;
}

} // namespace deluge::ports
