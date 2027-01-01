#include "ui/scenes/bind/ports/device_actions.h"
#include "app/pad_timing.h"
#include "definitions_cxx.hpp"
#include "deluge.h"
#include "io/midi/midi_settings_app.h"
#include "model/settings/runtime_feature_settings.h"
#include "ports/device_actions.h"
#include "ports/pad_timing.h"
#include "ports/shell_action_dispatch.h"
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
	int32_t step_pad_dimmer(int8_t detents) override {
		deluge::app::PadTiming* const timing = deluge::ports::pad_timing::installed();
		return timing != nullptr ? timing->step_dimmer(detents) : kMaxLedBrightness * 4;
	}
	std::optional<int32_t> step_pad_refresh_time(int8_t delta) override {
		deluge::app::PadTiming* const timing = deluge::ports::pad_timing::installed();
		return timing != nullptr ? timing->step_refresh_time(delta) : std::nullopt;
	}
};

} // namespace

deluge::ui::scenes::bind::DeviceActions& device_actions() {
	static HostDeviceActions actions;
	return actions;
}

} // namespace deluge::ports
