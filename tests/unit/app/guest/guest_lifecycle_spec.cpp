#include "base/notify/notice_queue.h"
#include "libdeluge/control_surface.h"
#include "support/fake_guest_ports.h"
#include "support/guest_rig.h"

#include "ui/scenes/context_menu/context_menu_scene.h"
#include <cstddef>
#include <cstdint>
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

using namespace guest_rig;

// clang-format off
describe guest_lifecycle("deluge::app::Guest: opening, closing and exiting", $ {

	// ---- lifecycle ----------------------------------------------------------------------------

	it("opens by pushing the scene it was given, and refuses when it was given none", _ {
		Rig r;
		expect(r.open()).to_be_true();
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		expect(r.base.enters).to_equal(1);

		// A guest nobody called `setInitialScene` on holds a default `SceneId`, whose kind is
		// `SceneKind::Null` -- unregistered, so `SceneStack::push` refuses it and the stack stays
		// empty. An empty guest would swallow every pad while drawing nothing, so that is a refused
		// open, not an open guest.
		Rig r2;
		expect(r2.guest.initial_scene().kind).to_equal(SceneKind::Null);
		expect(r2.guest.opened()).to_be_false();
		expect(r2.guest.shell().stack().depth()).to_equal(size_t(0));
	});

	it("keeps a SHIFT held as it opens, so a shortcut pad under SHIFT jumps from the menu it opened", _ {
		Rig r;
		// SHIFT down over the root view, then a shortcut pad opens the guest: the lowering saw the press, and the
		// guest's reading of the sticky-shift setting (off) must not drop it.
		r.guest.shell().lowering().seed_shift(true, false, 0);
		expect(r.open()).to_be_true();
		expect(r.guest.shell().lowering().shift()).to_be_true();
	});

	it("reopens with no pad held when it closed between a fed press and its release", _ {
		// SHIFT + a pad fed to the menu, the menu closed with the pad still down, the release then the root's: the next
		// visit must not still hold the pad (LEARN refuses while one is held).
		Rig r;
		r.base.claim = GridPadClaim::ShortcutsOnly;
		expect(r.open()).to_be_true();
		r.pad(3, 4, 64);
		r.guest.tick();
		expect(r.guest.shell().lowering().held_pads().test(3, 4)).to_be_true();
		expect(r.guest.exit()).to_be_true(); // the stack empties: the guest closes
		expect(r.open()).to_be_true();
		expect(r.guest.shell().lowering().held_pads().test(3, 4)).to_be_false();
	});

	it("feeds the release of a pad whose press it fed, and only that release", _ {
		// The menu takes a SHIFT + pad press; the release comes with SHIFT up and is no shortcut, but leaving it with
		// the root would leave the shell holding the pad for good. The shell decides a pad as it arrives from the board.
		Rig r;
		expect(r.open()).to_be_true();
		r.stack_handing_over(GridPadClaim::ShortcutsOnly);
		r.guest.shell().set_reads_board(true);
		const auto board_pad = [&r](uint8_t x, uint8_t y, int16_t velocity) {
			r.guest.shell().on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, velocity}, r.runtime.now_ms());
		};
		board_pad(3, 4, 64);
		r.over.shortcut = deluge::ui::shell::ShortcutPress::Pass;
		board_pad(3, 4, 0);
		r.guest.tick();
		expect(r.over.seen.size()).to_equal(size_t(2));
		expect(r.marker.seen.empty()).to_be_true();
		expect(r.guest.shell().lowering().held_pads().test(3, 4)).to_be_false();

		board_pad(6, 2, 64); // no shortcut: handed on
		board_pad(6, 2, 0);  // and so is its release
		board_pad(3, 4, 0);  // a second release of the fed pad is handed on
		r.guest.tick();
		expect(r.over.seen.size()).to_equal(size_t(2));
		expect(r.marker.seen.size()).to_equal(size_t(3));
	});

	it("re-opening starts a fresh stack rather than stacking the same scene twice", _ {
		Rig r;
		expect(r.open()).to_be_true();
		// Something pushed over the menu, and then the guest is opened again without having been
		// unwound -- e.g. a refused rollback, or a caller that opens it twice.
		expect(r.guest.shell().stack().push(SceneId{kOver, 0})).to_be_true();
		expect(r.guest.shell().stack().depth()).to_equal(size_t(2));

		expect(r.open()).to_be_true();
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		// Both scenes were exited by the reset before the new push, so neither is stacked twice --
		// which `SceneStack` has no coherent lifecycle for.
		expect(r.over.exits).to_equal(1);
		expect(r.base.exits).to_equal(1);
		expect(r.base.enters).to_equal(2);
	});

	it("resumes the input top on focus_regained, not a passive layer sitting above it", _ {
		Rig r;
		r.over.passive = true; // a popup / console line: drawn over, never taking input
		expect(r.open()).to_be_true();
		expect(r.guest.shell().stack().push(SceneId{kOver, 0})).to_be_true();
		r.base.resumes = 0;
		r.over.resumes = 0;

		r.guest.focus_regained();

		// `top()` is the passive layer; `input_top()` is the scene that genuinely gets input back,
		// and `Scene::on_resume`'s contract is about the latter.
		expect(r.guest.shell().stack().top().kind()).to_equal(kOver);
		expect(r.base.resumes).to_equal(1);
		expect(r.over.resumes).to_equal(0);
	});

	// ---- the long-press exit, both directions --------------------------------------------------------------

	it("pops one shell scene on the long-press exit and stays open while the stack still has one", _ {
		Rig r;
		expect(r.open()).to_be_true();
		expect(r.guest.shell().stack().push(SceneId{kOver, 0})).to_be_true();
		expect(r.guest.shell().stack().depth()).to_equal(size_t(2));

		const bool closed = r.guest.exit();

		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		expect(r.over.exits).to_equal(1);
		// Consumed, and the guest stays open: closing here would take the whole guest down for a Back that only
		// left one scene inside it.
		expect(closed).to_be_false();
		expect(fake_guest_ports::closed).to_equal(0);
	});

	it("leaves a context menu up on a long BACK", _ {
		// A context menu is left by its own BACK, not by the long-press exit.
		Rig r;
		expect(r.open()).to_be_true();
		expect(r.guest.shell().stack().push(SceneId{deluge::ui::scenes::context_menu::kContextMenuSceneKind, 0}))
		    .to_be_true();
		const bool closed = r.guest.exit();
		expect(closed).to_be_false();
		expect(r.guest.shell().stack().input_top().kind())
		    .to_equal(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		expect(r.guest.shell().stack().depth()).to_equal(size_t(2));
		expect(fake_guest_ports::closed).to_equal(0);
	});

	it("closes itself when the pop empties the stack, because nothing else will", _ {
		Rig r;
		expect(r.open()).to_be_true();
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));

		const bool closed = r.guest.exit();

		expect(r.guest.shell().stack().depth()).to_equal(size_t(0));
		expect(r.base.exits).to_equal(1);
		// The guest closes (`deluge::app::guest_closed`): with nothing over the root, an open guest would trap the user.
		expect(fake_guest_ports::closed).to_equal(1);
		// The exit answers that the guest closed.
		expect(closed).to_be_true();
	});

	it("is safe on an already-empty stack: it closes once and pops nothing", _ {
		Rig r;
		expect(r.guest.shell().stack().depth()).to_equal(size_t(0));
		const bool closed = r.guest.exit();
		expect(closed).to_be_true();
		expect(fake_guest_ports::closed).to_equal(1);
	});

	// ---- the SHORT Back, which is the exit a user actually performs -----------------------------
	//
	// `Guest::exit` above is the LONG press only. A short Back is fed into the shell like any other button and routed inside `Shell::tick`, where a scene can take itself off the stack
	// -- `MenuScene`'s `Action::Kind::Remove` at depth 0. If nothing closed the guest
	// when that emptied the stack, `deluge::app::guest()` would stay current, drawing nothing and swallowing
	// every later press.

	it("closes itself when a scene removes itself during the tick and empties the stack", _ {
		Rig r;
		expect(r.open()).to_be_true();
		r.base.remove_self_on_event = true;
		fake_guest_ports::reset();

		// The button is fed, not actioned: routing happens in `Shell::tick`, which only the guest's
		// `tick` calls. So nothing has closed yet at this point...
		r.button(deluge::ui::shell::ButtonId::Back, true);
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		expect(fake_guest_ports::closed).to_equal(0);

		// Reset AFTER the press and before the tick, so the arm assertion below is about the tick alone.
		fake_guest_ports::reset();

		// ...and the tick is what empties the stack and must therefore be what closes.
		r.guest.tick();

		expect(r.guest.shell().stack().depth()).to_equal(size_t(0));
		expect(fake_guest_ports::closed).to_equal(1);
		// And no re-arm on the close path: `deluge::app::guest_closed` cancels the wake itself before handing
		// focus to the root, so a wake asked for here would either be undone one line later or tick the root
		// with this guest's ask.
		expect(fake_guest_ports::wake_asked_ms()).to_equal(int32_t(-1));
	});

	it("does NOT close on a tick that leaves the stack occupied, and re-arms as usual", _ {
		// The other direction, and the one that makes the example above mean something: a guest
		// that closed on every tick would pass that one too.
		Rig r;
		r.base.timer = 120;
		expect(r.open()).to_be_true();
		fake_guest_ports::reset();

		r.guest.tick();

		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		expect(fake_guest_ports::closed).to_equal(0);
		expect(fake_guest_ports::wake_asked_ms()).to_equal(int32_t(120));
	});

	// ---- the close paths: what runs before deluge::app::guest_closed, and the services each open installs ---------

	it("installs the three services on every open, not only the first", _ {
		// `wireShellGuestServices()` is what `Shell::set_services` is called from. This suite never builds the `deluge_ui_scenes` closure,
		// so what it can assert is that `opened()` calls it -- **again on every open**, because the
		// song and `View`'s mod target can both have moved since the last one, and an unseeded
		// `ModKnobs` blanks the mod LEDs and both knob indicators rather than doing nothing.
		// What the three installed objects actually are is asserted where they can be built:
		// `tests/integration/ui/scenes/boot_wiring_spec.cpp`.
		Rig r;
		expect(fake_guest_ports::service_wirings).to_equal(0);
		expect(r.open()).to_be_true();
		expect(fake_guest_ports::service_wirings).to_equal(1);
		(void)r.guest.exit();
		expect(r.open()).to_be_true();
		expect(fake_guest_ports::service_wirings).to_equal(2);

		// A refused open does not wire: `deluge::app::open_guest` puts the open flag back on `false`, so there is
		// no guest to serve.
		Rig refused;
		expect(fake_guest_ports::service_wirings).to_equal(0); // the Rig ctor reset the counter
		refused.guest.set_initial_scene(SceneId{SceneKind::Null, 0});
		expect(refused.guest.opened()).to_be_false();
		expect(fake_guest_ports::service_wirings).to_equal(0);
	});

	it("closes when only an input-transparent overlay is left, running the close hook first", _ {
		static int hook_calls = 0;
		static int closed_at_hook = 0;
		hook_calls = 0;
		Rig r;
		expect(r.open(kBase)).to_be_true();
		r.over.passive = true;
		expect(r.guest.shell().stack().push(SceneId{kOver, 0})).to_be_true();
		deluge::app::Guest::set_close_hook([](uint32_t /*now_ms*/, bool /*popups_stay*/) {
			hook_calls++;
			closed_at_hook = fake_guest_ports::closed;
		});
		expect(r.guest.shell().stack().remove(kBase)).to_be_true();
		r.guest.tick();
		expect(hook_calls).to_equal(1);
		expect(closed_at_hook).to_equal(0);
		expect(fake_guest_ports::closed).to_equal(1);
		expect(r.guest.shell().stack().depth()).to_equal(size_t(0));
		deluge::app::Guest::set_close_hook(nullptr);
		r.over.passive = false;
	});

	it("closes on Back when only an input-transparent overlay is left over the popped scene", _ {
		Rig r;
		expect(r.open(kBase)).to_be_true();
		r.over.passive = true;
		expect(r.guest.shell().stack().push(SceneId{kOver, 0})).to_be_true();
		expect(r.guest.exit()).to_be_true();
		expect(fake_guest_ports::closed).to_equal(1);
		r.over.passive = false;
	});

	it("saves nothing when the menu closing is not the settings menu", _ {
		Rig r;
		expect(r.open(kBase)).to_be_true();
		fake_guest_ports::settings_menu_closing = false;
		const uint32_t raises = deluge::base::notify::working_raises();

		expect(r.guest.exit()).to_be_true();
		expect(fake_guest_ports::settings_saves).to_equal(0);
		expect(deluge::base::notify::working_raises()).to_equal(raises);
	});

	it("shows the working animation while it saves the settings, and takes it down after", _ {
		Rig r;
		expect(r.open(kBase)).to_be_true();

		expect(r.guest.exit()).to_be_true();
		expect(fake_guest_ports::settings_save_saw_working).to_be_true();
		expect(deluge::base::notify::working_up()).to_be_false();
	});

	it("runs the settings save, the drum creator's discard and the slicer's release on both close paths, before the "
	   "guest closes", _ {
		// The settings save runs before the guest closes; `Guest::close` is the body of both of the guest's close
		// paths, so both must reach it, and neither survive path may.
		{
			Rig r;
			expect(r.open(kBase)).to_be_true();
			expect(r.guest.shell().stack().push(SceneId{kOver, 0})).to_be_true();

			expect(r.guest.exit()).to_be_false();
			expect(fake_guest_ports::settings_saves).to_equal(0);

			expect(r.guest.exit()).to_be_true();
			expect(fake_guest_ports::settings_saves).to_equal(1);
			expect(fake_guest_ports::settings_save_saw_close).to_be_false();
			expect(fake_guest_ports::drum_creator_discards).to_equal(1);
			expect(fake_guest_ports::drum_creator_discard_saw_close).to_be_false();
			expect(fake_guest_ports::slicer_releases).to_equal(1);
			expect(fake_guest_ports::slicer_release_saw_close).to_be_false();
			expect(fake_guest_ports::closed).to_equal(1);
		}
		{
			// The short-Back path: the scene removes itself inside the tick (the tick's `depth() == 0`
			// close).
			Rig r;
			expect(r.open()).to_be_true();
			r.base.remove_self_on_event = true;
			r.button(deluge::ui::shell::ButtonId::Back, true);
			fake_guest_ports::reset();
			expect(fake_guest_ports::settings_saves).to_equal(0);

			r.guest.tick();
			expect(fake_guest_ports::settings_saves).to_equal(1);
			expect(fake_guest_ports::settings_save_saw_close).to_be_false();
			expect(fake_guest_ports::drum_creator_discards).to_equal(1);
			expect(fake_guest_ports::drum_creator_discard_saw_close).to_be_false();
			expect(fake_guest_ports::slicer_releases).to_equal(1);
			expect(fake_guest_ports::slicer_release_saw_close).to_be_false();
			expect(fake_guest_ports::closed).to_equal(1);
		}
	});

	it("refuses a long-press Back while a slice is out, and closes once it is not", _ {
		// A slice that is out lands in the kit it was asked for, so the guest must not close under it.
		Rig r;
		expect(r.open(kBase)).to_be_true();
		fake_guest_ports::slice_out = true;
		expect(r.guest.exit()).to_be_false();
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		expect(fake_guest_ports::closed).to_equal(0);

		fake_guest_ports::slice_out = false;
		expect(r.guest.exit()).to_be_true();
		expect(fake_guest_ports::closed).to_equal(1);
	});
});
// clang-format on

DELUGE_SPEC(guest_lifecycle_spec, guest_lifecycle)
