#pragma once

/// @file
/// @brief A shell over fake surfaces and fake ports that drives a browser scene as the board would: buttons, the select
///        and horizontal encoders, and the QWERTY keys. Listings come from a `FakeLister` the example fills, so no
///        example reads or writes the card.

#include "libdeluge/control_surface.h"
#include "support/board_buttons.h"
#include "support/mocks/fake_surfaces.h"
#include "support/outcome_capture.h"

#include "base/notify/notice_queue.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include <cstdint>
#include <string_view>
import deluge.ui.widgets.grid.keyboard;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

namespace deluge::ui::scenes::spec {

/// @brief The pad that types @p c on the QWERTY layout, found by asking the toolkit's own lookup.
struct KeyPad {
	int32_t x = -1, y = -1;
};
inline KeyPad key_pad_for(char c) {
	for (int32_t y = 0; y < 8; y++) {
		for (int32_t x = 0; x < deluge::ui::widgets::grid::kTextKeyboardCols; x++) {
			if (deluge::ui::widgets::grid::text_keyboard_char_at(deluge::ui::widgets::grid::KeyboardLayoutKind::Qwerty,
			                                                     x, y, deluge::ui::widgets::grid::kTextKeyboardHomeRow,
			                                                     false)
			    == c) {
				return KeyPad{x, y};
			}
		}
	}
	return KeyPad{};
}

/// @brief A shell on the application's scene registry over fake surfaces, with the board's inputs as methods. A
///        derived rig adds the ports it binds and opens its scene.
class BoardDriver {
public:
	BoardDriver() = default;
	BoardDriver(const BoardDriver&) = delete;
	BoardDriver& operator=(const BoardDriver&) = delete;
	~BoardDriver() { unwind(); }
	/// @brief Pop every scene, so each runs its `on_exit`. A rig that owns the ports its scene was opened over calls
	///        this first in its own destructor: the ports go before the base does.
	void unwind() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}

	deluge::ui::shell::SceneRegistry reg = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell{fake, deluge::ui::scenes::deluge_profile(), reg, deluge::ui::shell::Services{},
	                               deluge::ui::shell::ShellConfig{}};
	uint32_t now = 1000;

	/// @brief Tick for @p ms, as the shell's own loop would.
	void run(uint32_t ms) {
		for (uint32_t t = 0; t < ms; t += 10) {
			shell.tick(now += 10);
		}
	}
	void button(deluge::ui::shell::ButtonId b, bool on) {
		const auto [x, y] = board_xy(b);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, now);
		run(20);
	}
	/// @brief A click: press, a tick, release, a tick.
	void press(deluge::ui::shell::ButtonId b) {
		button(b, true);
		button(b, false);
	}
	/// @brief Press @p b, let @p ms pass, release.
	void hold_for(deluge::ui::shell::ButtonId b, uint32_t ms) {
		button(b, true);
		run(ms);
		button(b, false);
	}
	/// @brief @p detents clicks of the select encoder (the hardware's detents are two edges).
	void turn(int16_t detents) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 3, 0, static_cast<int16_t>(detents * 2)}, now);
		run(20);
	}
	/// @brief @p detents clicks of the horizontal encoder.
	void scroll(int16_t detents) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 1, 0, static_cast<int16_t>(detents * 2)}, now);
		run(20);
	}
	void pad(int32_t x, int32_t y, bool down) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, static_cast<uint8_t>(x), static_cast<uint8_t>(y),
		                                      static_cast<int16_t>(down ? 64 : 0)},
		                     now);
		run(20);
	}
	/// @brief Press and release the pad that types @p c.
	void type(char c) {
		const KeyPad p = key_pad_for(c);
		pad(p.x, p.y, true);
		pad(p.x, p.y, false);
	}
	void type(std::string_view s) {
		for (const char c : s) {
			type(c);
		}
	}
	void backspace() { type(deluge::ui::widgets::grid::kTextKeyboardBackspace); }
	/// @brief The key pad for @p c goes down and stays down.
	void key_down(char c) {
		const KeyPad p = key_pad_for(c);
		pad(p.x, p.y, true);
	}
	void key_up(char c) {
		const KeyPad p = key_pad_for(c);
		pad(p.x, p.y, false);
	}
	void enter_key() { type(deluge::ui::widgets::grid::kTextKeyboardEnter); }

	/// @return The kind of the scene taking input, or Null with the stack empty.
	[[nodiscard]] deluge::ui::shell::SceneKind top_kind() {
		return shell.stack().depth() == 0 ? deluge::ui::shell::SceneKind::Null : shell.stack().input_top().kind();
	}
	/// @brief Drop the notices the scenes raised, so the next read sees only the next gesture's.
	static void drain_notices() {
		uitest::present_outcomes();
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
	}
};

} // namespace deluge::ui::scenes::spec
