/// @file
/// @brief `Guest::tick`'s polls after the tick -- the menu's transition record and the browser host's
///        held answers: that they happen, how often, on which paths, and after what.
///
/// `deluge::gui::ui::dispatchMenuTransitions()` is stubbed here (`tests/unit/app/guest/support/fake_guest_ports.cpp`):
/// the real one reads `deluge::ui::scenes::menu_scene()` and drives the automation view, neither of which this suite
/// links (`tests/trees/host/CMakeLists.txt`). What is left is the call site, which is what the hazard is about: the
/// record is a one-slot outbox that announces nothing (`MenuScene::take_transition`), so nothing in the shell or the
/// scene fails when a tick skips the poll. Only these examples can.

#include "app/hold_time.h"
#include "app/ui_host.h"
#include "libdeluge/control_surface.h"
#include "support/fake_control_surface.h"
#include "support/fake_guest_ports.h"

#include "app/guest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.oled.frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.scene;

using deluge::app::Guest;
using namespace deluge::ui::shell;

namespace {

constexpr SceneKind kBase = SceneKind::FirstApp;

/// @brief A scene that counts the three things an ordering question about the tick can be asked
///        against: what it drew, what it was handed, and whether its `after_render` has run.
///
/// Nothing here is a stand-in for `MenuScene`. It is a stand-in for *a scene inside `Shell::tick`*:
/// step 3 routes input to `handle()`, the render steps call `render_oled`, and step 7 calls
/// `after_render()` for every scene that rendered. A request is filed
/// from that last hook, which is why "did `after_render` already run when the poll happened" is the
/// question worth asking rather than "was a request waiting".
class ProbeScene final : public Scene {
public:
	SceneKind kind() const override { return kBase; }

	void render_oled(SurfaceRole, deluge::ui::widgets::oled::OledFrame& frame) override {
		renders++;
		// Real ink, so a tick that rendered is distinguishable from one that did not by something
		// other than this counter if an example ever needs it to be.
		frame.hline(3, 0, 100);
	}

	Result handle(const UiEvent&, const UiContext&) override {
		events++;
		if (remove_self_on_event) {
			// `MenuScene`'s answer to Back at depth 0 (`MenuScene::handle_event`'s Back arm),
			// reduced to the one thing this file needs: a scene that takes itself off the stack
			// from inside the tick's routing, which is what sends the guest's `tick` down its close
			// arm.
			Result r;
			r.handled = true;
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kBase});
			return r;
		}
		// Unhandled, so the event is delivered and nothing else about the tick changes.
		return Result::unhandled();
	}

	Result after_render() override {
		after_renders++;
		return {};
	}

	std::optional<uint32_t> next_timer() const override { return timer; }

	/// How many `render_oled` calls this scene has had.
	int renders = 0;
	/// How many events have been routed to it.
	int events = 0;
	/// How many `after_render()` calls it has had -- i.e. how many times step 7 has run for it.
	int after_renders = 0;
	/// Make `handle` take this scene off the stack, the way `MenuScene` answers Back at depth 0.
	bool remove_self_on_event = false;
	/// What `next_timer()` answers. `std::nullopt` -- `Scene`'s own default -- unless set.
	std::optional<uint32_t> timer{};
};

/// @brief A `Guest` over a one-entry table, with both sets of legacy fakes reset.
///
/// The same shape as `support/guest_rig.h`'s `Rig` and for the same reason -- `fill()` is a
/// member-function call in the initialiser list so the table is populated before the guest's
/// constructor reads the registry.
struct Rig {
	ProbeScene base{};
	std::array<Scene*, kMaxSceneKinds> table{};
	SceneRegistry reg{std::span<Scene* const>{table}};
	deluge::app::UiHost runtime;
	deluge::app::Guest guest{runtime};

	Rig() : runtime(fill(), kDelugeBoard, deluge_profile()) {
		fake_control_surface::reset();
		fake_guest_ports::reset();
		// The guest is the current host, which the ui pass ticks -- and what `UiHost::rearm`'s guard reads.
		guest.set_open(true);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	/// @brief Press (@p on) or release @p b on the board: the shell takes it at its next tick, as the ui pass feeds it.
	void button(deluge::ui::shell::ButtonId b, bool on) {
		const deluge::ui::shell::BoardProfile& p = runtime.shell().lowering().profile();
		const auto at = std::ranges::find(p.button_by_matrix, b);
		const auto i = static_cast<size_t>(std::distance(p.button_by_matrix.begin(), at));
		// As the ui pass feeds it: the hold time taken up first, the event stamped with the host's clock.
		runtime.shell().lowering().set_hold_time_ms(deluge::app::hold_time_ms());
		runtime.shell().on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, static_cast<uint8_t>(i % p.button_cols),
		                                                static_cast<uint8_t>(i / p.button_cols),
		                                                static_cast<int16_t>(on ? 1 : 0)},
		                               runtime.now_ms());
	}
	~Rig() {
		// The callback below captures this rig by reference and the fake that holds it outlives
		// every example. Clearing it here rather than at the end of the one example that sets it
		// means a later example cannot call a lambda over a destroyed `Rig` even if it forgets --
		// and `fake_guest_ports::reset()` in the constructor is the belt to this file's braces.
		fake_guest_ports::on_transition_dispatch = nullptr;
		fake_guest_ports::on_browser_answer_delivery = nullptr;
	}

	const SceneRegistry& fill() {
		table[static_cast<size_t>(kBase)] = &base;
		return reg;
	}

	bool open() {
		guest.set_initial_scene(SceneId{kBase, 0});
		return guest.opened();
	}
};

/// @brief Put the guest's clock at \p ms: `deluge::app::UiHost::now_ms()` counts legacy's audio-sample counter, 44
/// samples
///        a millisecond.
void set_clock_ms(uint32_t ms) {
	AudioEngine::audioSampleTimer = ms * 44;
}

} // namespace

// clang-format off
describe guest_tick_polls("deluge::app::Guest -- the menu transition poll in the tick", $ {

	it("polls on a tick that routed nothing and rendered nothing, which is the whole hazard", _ {
		// No `Action` announces a waiting record, so a poll gated on "something happened this tick" would look correct
		// and would strand a record filed on the tick before it. This is the example that says the poll is not gated
		// on anything.
		Rig r;
		expect(r.open()).to_be_true();

		// One tick to settle the first frame. Asserted rather than assumed, because everything
		// below is "and now nothing renders" -- which a scene that never rendered at all would
		// satisfy for the wrong reason.
		set_clock_ms(10);
		r.guest.tick();
		expect(r.base.renders).to_be_greater_than(0);

		const int settled_renders = r.base.renders;
		fake_guest_ports::transition_dispatches = 0;

		for (uint32_t i = 0; i < 5; i++) {
			set_clock_ms(20 + i * 10);
			r.guest.tick();
		}

		// Nothing was fed, so nothing was routed; nothing asked for a repaint, so nothing was drawn.
		expect(r.base.events).to_equal(0);
		expect(r.base.renders).to_equal(settled_renders);
		// And the poll ran on every one of those five ticks regardless, exactly once each.
		expect(fake_guest_ports::transition_dispatches).to_equal(5);
	});

	it("polls AFTER Shell::tick, so a record this tick's after_render filed is taken this tick", _ {
		// A record is filed by `MenuScene::after_render`, which `Shell::tick` runs. A poll above the tick reads the
		// outbox before it can have been filled and is always one tick late. The scene here files nothing; what it
		// records is the two facts that make "the poll was after the tick" true: routing had already happened, and
		// `after_render` had already run.
		Rig r;
		expect(r.open()).to_be_true();

		int events_at_poll = -1;
		int after_renders_at_poll = -1;
		fake_guest_ports::on_transition_dispatch = [&r, &events_at_poll, &after_renders_at_poll] {
			events_at_poll = r.base.events;
			after_renders_at_poll = r.base.after_renders;
		};

		// Fed, not actioned: the guest's input hooks only queue, and `Shell::pump_input` -- which
		// only `Shell::tick` calls -- is what routes. So at this point the
		// scene has seen nothing.
		r.button(deluge::ui::shell::ButtonId::Back, true);
		expect(r.base.events).to_equal(0);
		expect(r.base.after_renders).to_equal(0);

		set_clock_ms(10);
		r.guest.tick();

		expect(fake_guest_ports::transition_dispatches).to_equal(1);
		// Both are strictly stronger than "the poll happened": each is false if the call moves above
		// `shell_.tick(now)`, and neither can be satisfied by a poll that merely ran.
		expect(events_at_poll).to_equal(1);
		expect(after_renders_at_poll).to_equal(1);
	});

	it("polls on the tick that closes the guest, which returns before the re-arm", _ {
		// The tick's close arm returns: it does not fall through to `UiHost::rearm`, because
		// `deluge::app::guest_closed` cancels the wake itself. So "after the tick and before the re-arm" is satisfied by two different lines, and only one of them
		// is on every path. A record filed earlier in this same tick and left in the outbox would sit there until the
		// guest was next opened and ticked.
		Rig r;
		expect(r.open()).to_be_true();
		r.base.remove_self_on_event = true;

		r.button(deluge::ui::shell::ButtonId::Back, true);
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));

		// Reset AFTER the press and before the tick, so both counts below are about the tick alone.
		fake_guest_ports::reset();
		set_clock_ms(10);
		r.guest.tick();

		// The close really did happen on this tick -- otherwise this example is asserting the poll
		// on an ordinary tick and saying "close path" about it.
		expect(r.guest.shell().stack().depth()).to_equal(size_t(0));
		expect(fake_guest_ports::closed).to_equal(1);
		expect(fake_guest_ports::wake_asked_ms()).to_equal(int32_t(-1));

		expect(fake_guest_ports::transition_dispatches).to_equal(1);
	});
});

describe shell_browser_answers("deluge::app::Guest delivering the browser host's held answers as it closes", $ {

	it("delivers them as the guest closes, after its stack's exits have run", _ {
		// A browser leaving asks its host to stop the preview from `on_exit`, and the host holds that answer: the
		// close's stack reset is the last exit, so the delivery must come after it, or the answer waits for a tick this
		// guest no longer has.
		Rig r;
		expect(r.open()).to_be_true();
		set_clock_ms(10);
		r.guest.tick();
		// The scene is still stacked as the close begins, so its exit runs inside the close's reset.
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));
		int depth_at_delivery = -1;
		fake_guest_ports::on_browser_answer_delivery = [&r, &depth_at_delivery] {
			depth_at_delivery = static_cast<int>(r.guest.shell().stack().depth());
		};
		fake_guest_ports::browser_answer_deliveries = 0;

		r.guest.close_now();

		expect(fake_guest_ports::browser_answer_deliveries).to_equal(1);
		expect(depth_at_delivery).to_equal(0);
	});

	it("delivers them on a teardown of every UI, after its stack's exits have run", _ {
		Rig r;
		expect(r.open()).to_be_true();
		set_clock_ms(10);
		r.guest.tick();
		int depth_at_delivery = -1;
		fake_guest_ports::on_browser_answer_delivery = [&r, &depth_at_delivery] {
			depth_at_delivery = static_cast<int>(r.guest.shell().stack().depth());
		};
		fake_guest_ports::browser_answer_deliveries = 0;
		expect(r.guest.shell().stack().depth()).to_equal(size_t(1));

		r.guest.uis_taken_down();

		expect(fake_guest_ports::browser_answer_deliveries).to_equal(1);
		expect(depth_at_delivery).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(guest_tick_polls_spec, guest_tick_polls, shell_browser_answers)
