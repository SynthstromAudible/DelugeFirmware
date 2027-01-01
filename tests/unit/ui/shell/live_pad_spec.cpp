// The shell's headers reach libdeluge/types.h, whose DelugeFileLocation::context the cppspec `context` macro would
// rewrite, so they come before anything that includes cppspec.
#include "libdeluge/control_surface.h"
#include "support/mocks/fake_surfaces.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.oled.frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;
using namespace deluge::ui::shell;

namespace {

constexpr SceneKind kRoot = SceneKind::FirstApp;
constexpr SceneKind kOver = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 1);

/// @brief A root scene that plays notes on the left half of the grid: it claims those pads for the live path, and
///        logs every event it handles, in order, with how many of its own `tick`s had run (the shell routes a tick's
///        input before it ticks the scenes, so an event the second shell tick routes logs `@1`).
class NoteRoot final : public Scene {
public:
	SceneKind kind() const override { return kRoot; }
	bool is_root() const override { return true; }
	bool claims_live_pad(uint8_t x, uint8_t /*y*/) const override {
		return claiming && (status_column_only ? x == kStatusColumn : x < 8);
	}
	void render_oled(SurfaceRole, deluge::ui::widgets::oled::OledFrame&) override {}
	void render_grid(deluge::ui::widgets::grid::GridFrame&) override {}
	Result handle(const UiEvent& event, const UiContext&) override {
		if (event.kind == UiEvent::Kind::Pad) {
			log += std::to_string(event.x) + (event.on ? "+" : "-") + "@" + std::to_string(*ticks) + " ";
		}
		else if (event.kind == UiEvent::Kind::Button) {
			log += std::string{"B"} + (event.on ? "+" : "-") + "@" + std::to_string(*ticks) + " ";
		}
		Result r;
		r.handled = true;
		return r;
	}
	void tick(uint32_t) override { ++*ticks; }
	bool claiming = true;
	/// Claims the status column alone, as the arranger does (its mutes land at the press, its instances at the tick).
	bool status_column_only = false;
	static constexpr uint8_t kStatusColumn = 16;
	std::string log;
	int* ticks = nullptr;
};

/// @brief A scene over the root, taking every input.
class Over final : public Scene {
public:
	SceneKind kind() const override { return kOver; }
	void render_oled(SurfaceRole, deluge::ui::widgets::oled::OledFrame&) override {}
	Result handle(const UiEvent& event, const UiContext&) override {
		if (event.kind == UiEvent::Kind::Pad) {
			++pads;
		}
		Result r;
		r.handled = true;
		return r;
	}
	int pads = 0;
};

std::array<Scene*, 19> table_for(Scene& root, Scene& over) {
	std::array<Scene*, 19> t{};
	t[static_cast<size_t>(kRoot)] = &root;
	t[static_cast<size_t>(kOver)] = &over;
	return t;
}

DelugeInputEvent pad_ev(uint8_t x, uint8_t y, bool on) {
	return DelugeInputEvent{DELUGE_EVENT_PAD, x, y, static_cast<int16_t>(on ? 64 : 0)};
}

/// @brief A shell with the note root pushed and booted, and a tick counter the root reads.
struct Rig {
	BoardProfile profile = uitest::test_profile_input();
	int ticks = 0;
	NoteRoot root;
	Over over;
	std::array<Scene*, 19> table = table_for(root, over);
	SceneRegistry reg{std::span<Scene* const>{table}};
	uitest::FakeSurfaceSet fake{uitest::kBoard2, profile};
	Shell shell{fake, profile, reg, Services{}, ShellConfig{}};
	Rig() {
		root.ticks = &ticks;
		shell.boot();
		(void)shell.stack().push({kRoot, 0});
		shell.tick(0);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief The host's pad entry, as the root view's pad entry makes it (`deluge::app::pad_to_root`): live when the
	/// shell says the pad may go
	///        live, otherwise into the lowering.
	void pad(uint8_t x, uint8_t y, bool on, uint32_t now_ms) {
		if (shell.live_pad_open(x, y, on)) {
			(void)shell.route_live_pad(x, y, on ? 64 : 0, now_ms);
		}
		else {
			shell.on_board_event(pad_ev(x, y, on), now_ms);
		}
	}
};

} // namespace

// clang-format off
describe live_pad("shell::Shell's same-moment pad path", $ {
	it("hands a claimed press to the root at once, before the next tick", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		expect(r.root.log).to_equal(std::string{"2+@1 "});
		r.pad(2, 3, false, 6);
		expect(r.root.log).to_equal(std::string{"2+@1 2-@1 "});
		expect(r.shell.lowering().held_pads().test(2, 3)).to_equal(false);
	});

	it("keeps the pad held in the lowering while a live press is down", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		expect(r.shell.lowering().held_pads().test(2, 3)).to_equal(true);
	});

	it("leaves an unclaimed press to the tick", _ {
		Rig r;
		r.pad(12, 3, true, 5);
		expect(r.root.log).to_equal(std::string{});
		r.shell.tick(10);
		expect(r.root.log).to_equal(std::string{"12+@1 "});
	});

	it("queues a claimed press behind an event already waiting, so the order holds", _ {
		Rig r;
		r.pad(12, 3, true, 5);
		r.pad(2, 3, true, 6);
		expect(r.root.log).to_equal(std::string{});
		r.shell.tick(10);
		expect(r.root.log).to_equal(std::string{"12+@1 2+@1 "});
	});

	it("defers a claimed press while the card routine holds input, and replays it on release", _ {
		Rig r;
		r.shell.set_sd_busy(true);
		r.pad(2, 3, true, 5);
		expect(r.root.log).to_equal(std::string{});
		r.shell.set_sd_busy(false);
		r.shell.tick(10);
		expect(r.root.log).to_equal(std::string{"2+@1 "});
	});

	it("sends a live press's release the same way after the root stopped claiming it", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		r.root.claiming = false;
		r.pad(2, 3, false, 6);
		expect(r.root.log).to_equal(std::string{"2+@1 2-@1 "});
	});

	it("sends a live press's release the same way while an event waits for the tick", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		r.pad(12, 3, true, 6);
		r.pad(2, 3, false, 7);
		expect(r.root.log).to_equal(std::string{"2+@1 2-@1 "});
	});

	it("gives no live pads while a scene is over the root", _ {
		Rig r;
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(10);
		r.pad(2, 3, true, 15);
		expect(r.root.log).to_equal(std::string{});
		r.shell.tick(20);
		expect(r.over.pads).to_equal(1);
	});

	it("hands a live press's release to the root while a scene over it takes the input", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(10);
		expect(r.shell.release_live_pad(2, 3, 15)).to_equal(true);
		r.shell.tick(20);
		expect(r.root.log).to_equal(std::string{"2+@1 2-@2 "});
		expect(r.over.pads).to_equal(0);
		expect(r.shell.lowering().held_pads().test(2, 3)).to_equal(false);
	});

	it("leaves a release whose press did not go live to the caller", _ {
		Rig r;
		expect(r.shell.release_live_pad(2, 3, 5)).to_equal(false);
		expect(r.root.log).to_equal(std::string{});
	});

	it("keeps no live mark once the release went back, so a later queued press keeps its order", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(10);
		(void)r.shell.release_live_pad(2, 3, 15);
		(void)r.shell.stack().pop();
		r.shell.tick(20);
		r.pad(12, 3, true, 25);
		r.pad(2, 3, true, 26);
		r.pad(2, 3, false, 27);
		r.shell.tick(30);
		expect(r.root.log).to_equal(std::string{"2+@1 2-@2 12+@3 2+@3 2-@3 "});
	});

	it("drops its live marks when the root scene changes, so the new root's pads keep their order", _ {
		Rig r;
		r.pad(2, 3, true, 5);
		expect(r.shell.stack().replace_root({kRoot, 0})).to_equal(true);
		expect(r.shell.live_pad_open(2, 3, false)).to_equal(false);
	});

	it("hands the arranger's status column to the root at the press, and queues its main and audition pads", _ {
		Rig r;
		r.root.status_column_only = true;
		r.pad(16, 3, true, 5);
		r.pad(16, 3, false, 6);
		r.pad(4, 3, true, 7);
		r.pad(17, 3, true, 8);
		expect(r.root.log).to_equal(std::string{"16+@1 16-@1 "});
		r.shell.tick(10);
		expect(r.root.log).to_equal(std::string{"16+@1 16-@1 4+@1 17+@1 "});
	});

	it("gives no live pads while input is locked", _ {
		Rig r;
		r.shell.lowering().set_input_lock(true);
		expect(r.shell.live_pad_open(2, 3, true)).to_equal(false);
	});
});

describe back_hold("shell::Shell's BACK hold", $ {
	// Legacy's long press: BACK held for `LONG_PRESS_DURATION` runs the current UI's `exitUI`
	// (`origin/main:src/deluge/hid/buttons.cpp`, `TimerName::BACK_MENU_EXIT`), which leaves the scene over the root.
	const auto back = [](bool on) { return DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, static_cast<int16_t>(on ? 255 : 0)}; };
	const auto over_up = [](Rig& r) { return r.shell.stack().has_input_scene_above_root(); };

	it("leaves the scene over the root once BACK has been held for the long press, reading the board", _ {
		Rig r;
		r.shell.set_reads_board(true);
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(10);
		r.shell.on_board_event(back(true), 100);
		r.shell.tick(100);
		expect(r.shell.next_wake()).to_equal(std::optional<uint32_t>{500});
		r.shell.tick(499);
		expect(over_up(r)).to_be_true();
		r.shell.tick(500);
		expect(over_up(r)).to_be_false();
	});

	it("leaves nothing for a press let go before the long press, and only once for one held long", _ {
		Rig r;
		r.shell.set_reads_board(true);
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(10);
		r.shell.on_board_event(back(true), 100);
		r.shell.tick(100);
		r.shell.on_board_event(back(false), 300);
		r.shell.tick(300);
		r.shell.tick(600);
		expect(over_up(r)).to_be_true();
		r.shell.on_board_event(back(true), 700);
		r.shell.tick(700);
		r.shell.tick(1100);
		expect(over_up(r)).to_be_false();
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(1200);
		r.shell.tick(1600);
		expect(over_up(r)).to_be_true(); // the same press does not leave a second scene
	});

	it("leaves the hold to legacy's own timer while a host feeds the shell", _ {
		Rig r;
		(void)r.shell.stack().push({kOver, 0});
		r.shell.tick(10);
		r.shell.on_board_event(back(true), 100);
		r.shell.tick(100);
		r.shell.tick(600);
		expect(over_up(r)).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(live_pad_spec, live_pad, back_hold)
