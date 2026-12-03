/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/ui/note_edit_seam.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_runtime.h"
#include "ui/scenes/services/note_edit_session.h"

#include <type_traits>
#include <utility>

namespace deluge::gui::ui::note_edit {

namespace {

namespace services = deluge::ui::scenes::services;

static_assert(kSlots == services::kMaxEditPresses);
static_assert(kEditPadPressBufferSize == kSlots);

// `Press` is `EditPress` field for field, with `blurred` for `PressKind`: a field added to one is added to the other.
static_assert(std::is_same_v<decltype(Press::x), decltype(services::EditPress::x)>);
static_assert(std::is_same_v<decltype(Press::y), decltype(services::EditPress::y)>);
static_assert(std::is_same_v<decltype(Press::row), decltype(services::EditPress::row)>);
static_assert(std::is_same_v<decltype(Press::accidental_pitch), decltype(services::EditPress::accidental_pitch)>);
static_assert(std::is_same_v<decltype(Press::pos), decltype(services::EditPress::pos)>);
static_assert(std::is_same_v<decltype(Press::length), decltype(services::EditPress::length)>);
static_assert(std::is_same_v<decltype(Press::velocity), decltype(services::EditPress::velocity)>);
static_assert(std::is_same_v<decltype(Press::probability), decltype(services::EditPress::probability)>);
static_assert(std::is_same_v<decltype(Press::iterance), decltype(services::EditPress::iterance)>);
static_assert(std::is_same_v<decltype(Press::fill), decltype(services::EditPress::fill)>);
static_assert(std::is_same_v<decltype(Press::delete_on_release), decltype(services::EditPress::delete_on_release)>);
static_assert(std::is_same_v<decltype(Press::delete_on_scroll), decltype(services::EditPress::delete_on_scroll)>);
static_assert(std::is_same_v<decltype(Press::pressed_ms), decltype(services::EditPress::pressed_ms)>);
static_assert(sizeof(Press) == sizeof(services::EditPress));

static_assert(std::to_underlying(Axis::HORIZONTAL) == std::to_underlying(services::TurnAxis::HORIZONTAL));
static_assert(std::to_underlying(Axis::VERTICAL) == std::to_underlying(services::TurnAxis::VERTICAL));

services::NoteEditSession& session() {
	return shared_note_edit_session();
}

services::EditPress to_session(const Press& press) {
	return {
	    .x = press.x,
	    .y = press.y,
	    .row = press.row,
	    .accidental_pitch = press.accidental_pitch,
	    .kind = press.blurred ? services::PressKind::BLURRED_SQUARE : services::PressKind::NOTE,
	    .pos = press.pos,
	    .length = press.length,
	    .velocity = press.velocity,
	    .probability = press.probability,
	    .iterance = press.iterance,
	    .fill = press.fill,
	    .delete_on_release = press.delete_on_release,
	    .delete_on_scroll = press.delete_on_scroll,
	    .pressed_ms = press.pressed_ms,
	};
}

Press from_session(const services::EditPress& press) {
	return {
	    .x = press.x,
	    .y = press.y,
	    .row = press.row,
	    .accidental_pitch = press.accidental_pitch,
	    .blurred = press.kind == services::PressKind::BLURRED_SQUARE,
	    .pos = press.pos,
	    .length = press.length,
	    .velocity = press.velocity,
	    .probability = press.probability,
	    .iterance = press.iterance,
	    .fill = press.fill,
	    .delete_on_release = press.delete_on_release,
	    .delete_on_scroll = press.delete_on_scroll,
	    .pressed_ms = press.pressed_ms,
	};
}

constexpr services::TurnAxis to_session(Axis axis) {
	return static_cast<services::TurnAxis>(std::to_underlying(axis));
}

/// @brief Whether @p slot names a held press.
bool held(uint8_t slot) {
	return slot < kSlots && session().presses()[slot].has_value();
}

} // namespace

std::optional<uint8_t> press(const Press& press) {
	const std::optional<services::PressSlot> slot = session().press(to_session(press));
	if (!slot.has_value()) {
		return std::nullopt;
	}
	return std::to_underlying(*slot);
}

std::optional<Press> release(uint8_t slot) {
	const std::optional<services::EditPress> let_go = session().release(static_cast<services::PressSlot>(slot));
	if (!let_go.has_value()) {
		return std::nullopt;
	}
	return from_session(*let_go);
}

void end_all() {
	session().end_all();
}

std::optional<Press> at(uint8_t slot) {
	if (!held(slot)) {
		return std::nullopt;
	}
	return from_session(*session().presses()[slot]);
}

void update(uint8_t slot, const Press& press) {
	if (held(slot)) {
		session().at(static_cast<services::PressSlot>(slot)) = to_session(press);
	}
}

uint8_t count() {
	return static_cast<uint8_t>(session().count());
}

uint8_t count_on_row(uint8_t y) {
	return static_cast<uint8_t>(session().count_on_row(y));
}

std::optional<uint8_t> leftmost() {
	const std::optional<services::PressSlot> slot = session().leftmost();
	if (!slot.has_value()) {
		return std::nullopt;
	}
	return std::to_underlying(*slot);
}

bool held_long_enough() {
	return session().held_long_enough(now_ms());
}

std::optional<uint32_t> first_press_ms() {
	return session().first_press_ms();
}

std::optional<uint32_t> last_press_ms() {
	return session().last_press_ms();
}

void mark_turned() {
	session().mark_turned();
}

void block_turns(Axis axis) {
	session().block_turns(to_session(axis));
}

void unblock_turns(Axis axis) {
	session().unblock_turns(to_session(axis));
}

bool turns_blocked(Axis axis) {
	return session().turns_blocked(to_session(axis));
}

void horizontal_released() {
	session().horizontal_released(now_ms());
}

bool horizontal_quiet_for(uint32_t ms) {
	const std::optional<uint32_t> released = session().horizontal_released_ms();
	return !released.has_value() || now_ms() - *released >= ms;
}

uint32_t now_ms() {
	return shellRuntime().nowMs();
}

} // namespace deluge::gui::ui::note_edit
