#include "definitions_cxx.hpp" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include "gui/support/fake_legacy_ui.h"
#include "gui/ui/shell_runtime.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include "hid/button.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include "io/midi/device_registry.h"
#include "model/settings/runtime_feature_settings.h"
#include "storage/flash_storage.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include "support/shell_host_ui_rig.h"

#include "ui/shell/profile.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/router.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_buttons_spec' [-Werror,-Wmissing-prototypes]
#include <cstddef>
#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace shell_host_ui_rig;

// clang-format off
describe shell_host_ui_buttons("gui::ui::ShellHostUI: buttons, MIDI learn, handed events and a busy card", $ {

	// ---- MIDI learn: the four `UI` learn offers --------------------------------------------------
	//
	// Each override routes the message through the guest's chain as one `UiEvent` and answers with the chain's
	// answer, falling back to the base `UI` answer (legacy's learn mode reaching `View`) when nothing in the chain
	// used it. What the menu and `services::MidiLearn` do with the event is `tests/integration/ui/scenes`'s.

	it("each learn offer routes one event carrying the message, and falls back to the base answer", _ {
		Rig r;
		expect(r.open()).to_be_true();
		struct Case {
			UiEvent::Kind kind;
			uint8_t data1;
			uint8_t data2;
		};
		for (const Case c : {Case{UiEvent::Kind::MidiNoteOn, 64, 100}, Case{UiEvent::Kind::MidiProgramChange, 12, 0},
		                     Case{UiEvent::Kind::MidiCc, 74, 64}, Case{UiEvent::Kind::MidiPitchBend, 5, 70}}) {
			fakelegacyui::reset();
			r.base.seen.clear();
			bool handled = true;
			switch (c.kind) {
			case UiEvent::Kind::MidiNoteOn:
				handled = r.guest.noteOnReceivedForMidiLearn(fake_from(), 9, c.data1, c.data2);
				break;
			case UiEvent::Kind::MidiProgramChange:
				handled = r.guest.pcReceivedForMidiLearn(fake_from(), 9, c.data1);
				break;
			case UiEvent::Kind::MidiCc:
				handled = r.guest.ccReceivedForMidiLearn(fake_from(), 9, c.data1, c.data2);
				break;
			default:
				handled = r.guest.pitchBendReceivedForMidiLearn(fake_from(), 9, c.data1, c.data2);
				break;
			}
			expect(r.base.seen.size()).to_equal(size_t(1));
			expect(r.base.seen[0].ev.kind).to_equal(c.kind);
			expect(r.base.seen[0].ev.channel).to_equal(uint8_t(9));
			expect(r.base.seen[0].ev.data1).to_equal(c.data1);
			expect(r.base.seen[0].ev.data2).to_equal(c.data2);
			expect(deluge::midi::cable_of(r.base.seen[0].ev.device)).to_equal(&fake_cable());
			// `PatternScene` declines and this rig installs no services, so the base answer decides.
			expect(fakelegacyui::base_learn_offers).to_equal(1);
			expect(handled).to_be_false();
		}
	});

	it("a learn offer the chain uses goes no further", _ {
		Rig r;
		expect(r.open()).to_be_true();
		fakelegacyui::reset();
		r.base.handle_midi = true;
		expect(r.guest.ccReceivedForMidiLearn(fake_from(), 9, 74, 64)).to_be_true();
		expect(r.base.seen.size()).to_equal(size_t(1));
		expect(fakelegacyui::base_learn_offers).to_equal(0);
	});

	// ---- input: events a stacked scene hands on (`Shell::route_handed`) -----------------------------
	//
	// A scene stacked over the root may hand an event to another scene (the menu's note editors hand the clip they
	// edit its buttons and scroll turns); which events, and to whom, is `tests/integration/ui/scenes/note_mode_spec.cpp`'s.
	// What these pin is the guest's half: a handed event goes to that scene and is fed nowhere, a button answers
	// whether that scene took it, a scroll turn is dealt with, and the tick is armed for what it draws.

	// ---- input: a busy card ----------------------------------------------------------------------

	// ---- input: buttons ------------------------------------------------------------------------

	it("seeds the shell's sticky-shift setting from runtimeFeatureSettings when it opens", _ {
		// Legacy reads `ShiftIsSticky` at shift-release time (`commandToggleShift` in `hid/buttons.cpp`); the shell
		// reads its own `LoweringConfig` field, which defaults to false. Unseeded, a sticky-shift user's latched shift
		// is invisible to `ctx.shift` -- the whole gate on the menu's shortcut-pad jump (`MenuPads::handle_pad`,
		// `ui/scenes/menu/pads.cpp`).
		Rig on;
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, RuntimeFeatureStateToggle::On);
		expect(on.open()).to_be_true();
		expect(on.guest.shell().lowering().shift_is_sticky()).to_be_true();

		// Vary only the setting, on an otherwise identical guest.
		Rig off;
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, RuntimeFeatureStateToggle::Off);
		expect(off.open()).to_be_true();
		expect(off.guest.shell().lowering().shift_is_sticky()).to_be_false();
	});

});
// clang-format on

DELUGE_SPEC(shell_host_ui_buttons_spec, shell_host_ui_buttons)
