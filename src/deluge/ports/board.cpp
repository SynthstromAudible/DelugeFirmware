#include "ports/board.h"

#include "board_config.h"

import std.compat;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;

namespace deluge::ports::board {
namespace {

deluge::ui::shell::InputLowering*& installed() {
	PLACE_SDRAM_BSS static deluge::ui::shell::InputLowering* lowering = nullptr;
	return lowering;
}

} // namespace

void install(deluge::ui::shell::InputLowering* lowering) {
	installed() = lowering;
}

deluge::ui::shell::InputLowering* lowering() {
	return installed();
}

bool held(deluge::ui::shell::ButtonId button) {
	const deluge::ui::shell::InputLowering* const l = installed();
	return l != nullptr && l->held().has(button);
}

bool shift() {
	const deluge::ui::shell::InputLowering* const l = installed();
	return l != nullptr && l->shift();
}

bool pad_held(uint8_t x, uint8_t y) {
	const deluge::ui::shell::InputLowering* const l = installed();
	return l != nullptr && l->held_pads().test(x, y);
}

void spend_record_press() {
	if (deluge::ui::shell::InputLowering* const l = installed(); l != nullptr) {
		l->mark_press_used_up(deluge::ui::shell::ButtonId::Record);
	}
}

void clear_shift_sticky() {
	if (deluge::ui::shell::InputLowering* const l = installed(); l != nullptr) {
		l->clear_shift_sticky();
	}
}

} // namespace deluge::ports::board
