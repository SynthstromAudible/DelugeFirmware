/// @file
/// @brief The full factory reset from the settings menu re-applies, on the open guest, what main reads live.
///
/// A file of its own: `Deluge::factoryReset` rebuilds the MIDI singletons and rewrites the flash settings, which no
/// later example in the same process may inherit. The runner gives each file a fresh process and card copy.

#include "app/composition.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_action_dispatch.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/display/screensaver.h"
#include "model/settings/runtime_feature_settings.h"
#include "storage/flash_storage.h"

#include "ports/host_ports.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/registry.h"

#include "support/host_flash.h"

#include "ui/widgets/core/style.h"
#include <cstdint>

#include "hid/led/pad_timing.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::scenes::menu_scene;
using deluge::ui::scenes::context_menu::DescriptorId;
} // namespace

// clang-format off
describe reset_all("scenes::context_menu's full factory reset on the guest", $ {
	it("re-applies every live setting main reads, and leaves rounded corners as main does", _ {
		spec::ErasedFlash flash; // the reset programs the settings sector -- see `support/host_flash.h`
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports = deluge::ports::host_ports(); // the app's menu context carries the host's ports
		FlashStorage::accessibilityMenuHighlighting = MenuHighlighting::NO_INVERSION;
		deluge::gui::ui::pushShellHighlighting();
		FlashStorage::screensaverMode = ScreensaverMode::OFF;
		deluge::hid::display::Screensaver::settingsChanged();
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, RuntimeFeatureStateToggle::On);
		deluge::app::legacy_app().shell().lowering().set_shift_is_sticky(true);
		deluge::app::legacy_app().shell().lowering().seed_shift(/*pressed=*/false, /*stuck=*/true, 0);
		menu_scene().set_horizontal_menus(false);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::RoundedCorners, RuntimeFeatureStateToggle::Off);
		deluge::gui::ui::pushShellRoundedCorners();
		constexpr int32_t kDimmed = 5;
		deluge::hid::pad_timing::set_dimmer_interval(kDimmed);

		(void)deluge::ui::scenes::context_menu::descriptor(DescriptorId::ResetAll).accept(ctx, 0);

		expect(deluge::app::legacy_app().shell().surfaces().oled()[0].style->highlighting)
		    .to_equal(deluge::ui::widgets::core::Highlighting::PartialInversion);
		expect(deluge::app::legacy_app().shell().screensaver_idle_ms())
		    .to_equal(static_cast<uint32_t>(kDefaultScreensaverTimeoutMinutes) * 60000u);
		expect(deluge::app::legacy_app().shell().lowering().shift_is_sticky()).to_be_false();
		expect(deluge::app::legacy_app().shell().lowering().sticky()).to_be_true(); // the latch outlives the reset, as in main
		expect(menu_scene().menu_context().horizontal_menus).to_be_true();
		expect(runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RoundedCorners)).to_be_true(); // the default
		expect(deluge::hid::display::oled_canvas::Canvas::roundedCornersEnabled).to_be_false();
		expect(deluge::app::legacy_app().shell().surfaces().oled()[0].style->rounded).to_be_false();
		// Pad brightness is stale too: the stored default is reset, the dimmer keeps its level until the next boot.
		expect(deluge::hid::pad_timing::dimmer_interval()).to_equal(kDimmed);
	});
});
// clang-format on

DELUGE_SPEC(reset_all_spec, reset_all)
