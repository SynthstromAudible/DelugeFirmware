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

#include "ports/note_edit_seam.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_runtime.h"
#include "model/instrument/audition_holds.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/gesture.h"

import std.compat;
import deluge.base.containers.fixed_vector;

namespace deluge::ports::note_edit {

namespace {

namespace services = deluge::ui::scenes::services;

static_assert(kSlots == services::kMaxEditPresses);
static_assert(kRows == services::kNoteRowsOnScreen);
static_assert(kRows == kDisplayHeight);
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

static_assert(std::to_underlying(Surface::CLIP_GRID) == std::to_underlying(services::NoteSurface::CLIP_GRID));
static_assert(std::to_underlying(Surface::AUTOMATION_NOTES)
              == std::to_underlying(services::NoteSurface::AUTOMATION_NOTES));
static_assert(std::to_underlying(Surface::AUTOMATION_PARAMS)
              == std::to_underlying(services::NoteSurface::AUTOMATION_PARAMS));
static_assert(std::to_underlying(Surface::MENU_NOTE) == std::to_underlying(services::NoteSurface::MENU_NOTE));
static_assert(std::to_underlying(Surface::MENU_NOTE_ROW) == std::to_underlying(services::NoteSurface::MENU_NOTE_ROW));

services::NoteEditSession& session() {
	return deluge::gui::ui::shared_note_edit_session();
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
	    .first_note = press.first_note,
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
	    .first_note = press.first_note,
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

constexpr services::NoteSurface to_session(Surface surface) {
	return static_cast<services::NoteSurface>(std::to_underlying(surface));
}

constexpr std::optional<Surface> from_session(std::optional<services::NoteSurface> surface) {
	if (!surface.has_value()) {
		return std::nullopt;
	}
	return static_cast<Surface>(std::to_underlying(*surface));
}

/// @brief The row a selection names: @p row on @p clip, else @p pitch on it, else the clip's row with the default id.
project::RowAddress row_address(project::ClipId clip, std::optional<project::NoteRowId> row,
                                std::optional<int16_t> pitch) {
	if (!row.has_value() && pitch.has_value()) {
		return project::PitchRow{.clip = clip, .pitch = *pitch};
	}
	return project::NoteRowAddress{.clip = clip, .row = row.value_or(project::NoteRowId{})};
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

bool horizontal_quiet_for(uint32_t ms, uint32_t now_ms) {
	const std::optional<uint32_t> released = session().horizontal_released_ms();
	return !released.has_value() || now_ms - *released >= ms;
}

void audition_press(uint8_t y, project::ClipId clip, std::optional<project::NoteRowId> row,
                    std::optional<int16_t> pitch) {
	session().audition_press(y, row_address(clip, row, pitch));
}

void audition_resume(uint8_t y, project::ClipId clip, std::optional<project::NoteRowId> row,
                     std::optional<int16_t> pitch) {
	const bool edited = session().row_edited();
	const bool horizontal_blocked = session().turns_blocked(services::TurnAxis::HORIZONTAL);
	const bool vertical_blocked = session().turns_blocked(services::TurnAxis::VERTICAL);
	audition_press(y, clip, row, pitch);
	if (edited) {
		session().mark_row_edited();
	}
	if (horizontal_blocked) {
		session().block_turns(services::TurnAxis::HORIZONTAL);
	}
	if (vertical_blocked) {
		session().block_turns(services::TurnAxis::VERTICAL);
	}
}

void audition_release(uint8_t y) {
	session().audition_release(y);
	model::live_note::audition_release(y);
}

void leave_audition_mode() {
	session().leave_audition_mode();
}

void end_auditions() {
	session().end_auditions();
	model::live_note::audition_release_all();
}

bool row_auditioned(uint8_t y) {
	return y < kRows && session().auditioned_rows()[y];
}

std::bitset<kRows> auditioned_rows() {
	return session().auditioned_rows();
}

uint8_t auditioned_count() {
	return static_cast<uint8_t>(session().auditioned_rows().count());
}

std::optional<uint8_t> selected_y() {
	const std::optional<services::SelectedRow> selected = session().selected_row();
	if (!selected.has_value()) {
		return std::nullopt;
	}
	return selected->y;
}

std::optional<project::RowAddress> selected_row() {
	const std::optional<services::SelectedRow> selected = session().selected_row();
	if (!selected.has_value()) {
		return std::nullopt;
	}
	return selected->row;
}

void select_row(uint8_t y, project::ClipId clip, std::optional<project::NoteRowId> row, std::optional<int16_t> pitch) {
	session().select_row(y, row_address(clip, row, pitch));
}

std::optional<uint8_t> row_velocity(uint8_t y) {
	return session().row_velocity(y);
}

void set_row_velocity(uint8_t y, std::optional<uint8_t> velocity) {
	session().set_row_velocity(y, velocity);
}

bool silent() {
	return session().silent();
}

void set_silent(bool silent) {
	session().set_silent(silent);
}

bool row_edited() {
	return session().row_edited();
}

void mark_row_edited() {
	session().mark_row_edited();
}

void start_blink() {
	session().start_blink();
}

void stop_blink() {
	session().stop_blink();
}

void toggle_flash() {
	session().toggle_flash();
}

bool blinking() {
	return session().blinking();
}

bool flash_on() {
	return session().flash_on();
}

bool remember(const Press& press) {
	return session().remember(to_session(press));
}

void forget_remembered() {
	session().forget_remembered();
}

uint8_t remembered_count() {
	return static_cast<uint8_t>(session().remembered().size());
}

std::optional<Press> remembered(uint8_t i) {
	const std::span<const services::EditPress> kept = session().remembered();
	if (i >= kept.size()) {
		return std::nullopt;
	}
	return from_session(kept[i]);
}

base::containers::FixedVector<project::NoteSpan, kSlots> note_targets() {
	return session().note_targets();
}

project::NoteSpan span_of(const Press& press) {
	return {.row = press.row, .pos = press.pos, .length = press.blurred ? press.length : 0u};
}

bool in_span(int32_t pos, const project::NoteSpan& span) {
	const auto from = static_cast<int32_t>(span.pos);
	return span.length > 0 ? pos >= from && static_cast<uint32_t>(pos - from) < span.length : pos == from;
}

uint8_t mean_velocity(uint32_t sum, uint32_t count) {
	return count == 0 ? 0 : static_cast<uint8_t>(static_cast<double>(sum) / static_cast<double>(count));
}

void take(Surface surface) {
	session().take(to_session(surface));
}

void give_up(Surface surface) {
	session().give_up(to_session(surface));
}

std::optional<Surface> owner() {
	return from_session(session().owner());
}

std::optional<Surface> root_surface() {
	return from_session(session().root_surface());
}

std::optional<Surface> audition_owner(uint8_t y) {
	return from_session(session().audition_owner(y));
}

uint32_t now_ms() {
	return deluge::gui::ui::shellRuntime().nowMs();
}

deluge::ui::shell::Gestures gestures() {
	return session().gestures();
}

} // namespace deluge::ports::note_edit
