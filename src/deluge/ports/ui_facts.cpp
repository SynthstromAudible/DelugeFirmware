#include "ui/scenes/bind/ports/ui_facts.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/ui/root_ui.h" // IWYU pragma: keep — defines RootUI, whose pointer is compared with a UI pointer (a conversion to its base)
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ports/board.h"
#include "ports/knob_focus.h"
#include "ports/ui_facts.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "project/owner_plugin.h"
#include "ui/scenes/performance/performance_scene.h"

#include "libdeluge/build_identity.h"
#include "serialization/release_version.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/shell/scene.h"

#include "serialization/semver.h"
#include "ui/scenes/bind/ports/ui_facts.h"
import std.compat;

import deluge.serialization.display_version;

// The battery's voltage, which the main loop sets (src/deluge/deluge.cpp). Declared at global scope: a namespaced
// declaration would name a different, unlinked variable.
extern uint16_t batteryMV;
extern uint8_t batteryCurrentRegion;

namespace deluge::ports {
namespace {

using deluge::ui::scenes::bind::PerformanceEditing;

// The port converts these by value.
static_assert(std::to_underlying(PerformanceEditing::Disabled) == std::to_underlying(PerformanceEditingMode::DISABLED));
static_assert(std::to_underlying(PerformanceEditing::Value) == std::to_underlying(PerformanceEditingMode::VALUE));
static_assert(std::to_underlying(PerformanceEditing::Param) == std::to_underlying(PerformanceEditingMode::PARAM));

class HostUiFacts final : public deluge::ui::scenes::bind::UiFacts {
public:
	[[nodiscard]] bool auditioning() const override { return isUIModeActive(UI_MODE_AUDITIONING); }
	[[nodiscard]] bool popup_showing() const override {
		// `display->hasPopup()` for the guest: its popups and notifications are scenes on its stack.
		for (const deluge::ui::shell::Scene* scene : deluge::gui::ui::shellRuntime().shell().stack().scenes()) {
			if (scene->kind() == deluge::ui::shell::SceneKind::Popup
			    || scene->kind() == deluge::ui::shell::SceneKind::Notification) {
				return true;
			}
		}
		return false;
	}
	[[nodiscard]] bool root_pad_held(uint8_t x, uint8_t y) const override {
		return deluge::ports::board::pad_held(x, y) && deluge::ports::view::root_takes_input();
	}
	[[nodiscard]] bool root_current() const override { return deluge::ports::view::root_takes_input(); }
	[[nodiscard]] bool mod_buttons_in_range() const override { return deluge::ports::mod_button_ui_mode_in_range(); }
	[[nodiscard]] PerformanceEditing performance_editing_mode() const override {
		// `EditingMode::readCurrentValue`: the performance view's editing mode.
		using deluge::ui::scenes::performance::EditingMode;
		switch (deluge::ui::scenes::performance::performance_scene().state().mode) {
		case EditingMode::Value:
			return PerformanceEditing::Value;
		case EditingMode::Param:
			return PerformanceEditing::Param;
		case EditingMode::Off:
			break;
		}
		return PerformanceEditing::Disabled;
	}
	[[nodiscard]] int32_t battery_millivolts() const override { return batteryMV; }
	[[nodiscard]] deluge::ui::scenes::bind::BatteryLevel battery_level() const override {
		using deluge::ui::scenes::bind::BatteryLevel;
		return batteryCurrentRegion == 0   ? BatteryLevel::Low
		       : batteryCurrentRegion == 1 ? BatteryLevel::Ok
		                                   : BatteryLevel::Charged;
	}
	[[nodiscard]] std::string_view firmware_version() const override { return firmwareVersion_.view(); }
	[[nodiscard]] bool ui_mode_none() const override { return isNoUIModeActive(); }
	[[nodiscard]] bool in_shortcut_pad_modes() const override {
		static constexpr uint32_t kShortcutPadUIModes[] = {UI_MODE_AUDITIONING,
		                                                   UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR, 0};
		return isUIModeWithinRange(kShortcutPadUIModes);
	}
	[[nodiscard]] bool shift_held() const override { return deluge::ports::board::shift(); }
	[[nodiscard]] std::optional<deluge::project::PluginParam> automation_selected_param() const override {
		if (automation_on_arranger_view()) {
			return currentSong != nullptr ? currentSong->selectedParam : std::nullopt;
		}
		const Clip* clip = getCurrentClip();
		return clip != nullptr ? clip->selectedParam : std::nullopt;
	}
	[[nodiscard]] int64_t sram_bytes() const override { return static_cast<int64_t>(deluge::memory::sram_size()); }
	[[nodiscard]] int32_t voices_sounding() const override {
		return AudioEngine::getNumVoices() + AudioEngine::getNumAudio();
	}
	[[nodiscard]] int32_t pic_firmware_version() const override { return picFirmwareVersion; }

private:
	/// The release version and the identity the image was built from, composed once: a stable view.
	deluge::serialization::DisplayVersion firmwareVersion_ = deluge::serialization::display_version(
	    deluge::serialization::kReleaseVersion, deluge::serialization::kPrerelease, deluge::serialization::kIsRelease,
	    deluge_build_identity()->commit, deluge_build_identity()->dirty);
};

} // namespace

const deluge::ui::scenes::bind::UiFacts& ui_facts() {
	static const HostUiFacts facts;
	return facts;
}

} // namespace deluge::ports
