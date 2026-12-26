/// @file
/// @brief `deluge::app::App`: the services it owns, over the shell it is given, installed into that shell.

#include "app/app.h"
#include "app/composition.h"
#include "gui/ui/shell_runtime.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/service.h"
#include "ui/shell/shell.h"

#include "libdeluge/control_surface.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

extern "C" void host_script_push_event(DelugeInputEventKind kind, uint8_t x, uint8_t y, int16_t value);

using deluge::app::App;
using deluge::ui::shell::Service;

namespace {

/// @brief A shell of its own, so installing a spec's services leaves the firmware's shell alone.
struct OwnShell {
	deluge::ui::shell::SceneRegistry reg = deluge::ui::scenes::scene_registry();
	deluge::gui::ui::ShellRuntime runtime{reg, deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
};

/// @brief What the last pass told its tick (`App::Tick`).
std::optional<bool> last_fed;

std::optional<uint32_t> record_fed(deluge::ui::shell::Shell& /*shell*/, uint32_t /*now_ms*/, bool fed) {
	last_fed = fed;
	return std::nullopt;
}

} // namespace

// clang-format off
describe app_object("deluge::app::App", $ {
	it("is the firmware's over the shell the legacy runtime keeps", _ {
		expect(&deluge::app::legacy_app().shell()).to_equal(&deluge::gui::ui::shellRuntime().shell());
	});

	it("serves the shell it was built over", _ {
		OwnShell own;
		App app{own.runtime.shell()};
		expect(&app.shell()).to_equal(&own.runtime.shell());
	});

	it("puts every service it owns into its shell's slots", _ {
		OwnShell own;
		App app{own.runtime.shell()};
		app.install_services();
		const deluge::ui::shell::Services& slots = own.runtime.shell().services();
		expect(slots.mod_knobs).to_equal(static_cast<Service*>(&app.knobs()));
		expect(slots.global_controls).to_equal(static_cast<Service*>(&app.controls()));
		expect(slots.midi_learn).to_equal(static_cast<Service*>(&app.learn()));
		expect(slots.load_save).to_equal(static_cast<Service*>(&app.load_save()));
		expect(slots.edits).to_equal(static_cast<Service*>(&app.edits()));
		// The scenes were handed this app's learn and controls: give them back the firmware's.
		deluge::app::legacy_app().install_services();
	});

	context("its ui pass", _ {
		it("tells its tick that a wake with nothing on the board fed it nothing", _ {
			OwnShell own;
			App app{own.runtime.shell()};
			app.set_tick(&record_fed);
			last_fed.reset();
			(void)app.ui_pass(1000);
			expect(last_fed).to_equal(std::optional<bool>{false});
		});

		it("tells its tick that a queued board event fed it", _ {
			OwnShell own;
			App app{own.runtime.shell()};
			app.set_tick(&record_fed);
			last_fed.reset();
			host_script_push_event(DELUGE_EVENT_NO_PRESSES, 0, 0, 0);
			(void)app.ui_pass(1000);
			expect(last_fed).to_equal(std::optional<bool>{true});
		});
	});
});
// clang-format on

DELUGE_SPEC(app_spec, app_object)
