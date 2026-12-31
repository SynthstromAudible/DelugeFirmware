/// @file
/// @brief The columns that act on the song and the instrument rather than on the notes: the scale mode column, the
///        DX7 operators and the session macros.

#include "project/keyboard_state.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/keyboard/columns/columns.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/macro_cell.h"

import std.compat;

import deluge.music.core;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.columns;

namespace deluge::ui::scenes::keyboard {

// --- Scale mode ----------------------------------------------------------------------------------

bool ScaleModeColumn::set_scale(music::ScaleChoice scale, ColumnContext& c) {
	if (c.edits == nullptr || !c.edits->set_scale(scale)) {
		return false;
	}
	c.scale = scale;
	return true;
}

void ScaleModeColumn::restore(ColumnContext& c) {
	project::ScaleModeColumnState& s = c.state.scale_mode;
	if (!s.previous_scale || !set_scale(*s.previous_scale, c)) {
		return;
	}
	if (const auto found = std::ranges::find(s.scales, *s.previous_scale); found != s.scales.end()) {
		s.current_pad = static_cast<int32_t>(found - s.scales.begin());
	}
}

void ScaleModeColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	const project::ScaleModeColumnState& s = c.state.scale_mode;
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool selected = s.scales[y] == c.scale;
		const bool supported =
		    std::holds_alternative<music::ScaleId>(s.scales[y]) && c.layout.supports_scale(s.scales[y]);
		const uint8_t base = selected ? 0xff : (supported ? 0x7f : 0);
		image[y][x] = gfx::Color{.r = base, .g = base, .b = selected ? uint8_t{0xf0} : uint8_t{0}};
	}
}

bool ScaleModeColumn::vertical(int32_t y, int32_t offset, ColumnContext& c) {
	project::ScaleModeColumnState& s = c.state.scale_mode;
	const music::ScaleRegistry& registry = music::built_in_scales();
	const music::Direction direction = offset < 0 ? music::Direction::Down : music::Direction::Up;
	music::ScaleChoice next = s.scales[y];
	// The next scale the song offers that no pad shows yet; with none, the pad keeps its own.
	for (std::size_t tries = 0; tries < registry.size() + 1; ++tries) {
		for (int32_t step = 0; step < std::abs(offset); ++step) {
			next = music::step_choice(registry, next, direction);
		}
		if ((c.port == nullptr || c.port->scale_offered(next)) && std::ranges::find(s.scales, next) == s.scales.end()) {
			s.scales[y] = next;
			break;
		}
	}
	return true;
}

void ScaleModeColumn::leave(ColumnContext& c) {
	if (c.state.scale_mode.previous_scale.has_value()) {
		restore(c);
	}
}

void ScaleModeColumn::pad(const PressedPad& pad, ColumnContext& c) {
	project::ScaleModeColumnState& s = c.state.scale_mode;
	const music::ScaleChoice scale = s.scales[pad.y];
	if (pad.active) {
		if (!c.layout.supports_scale(scale)) {
			return;
		}
		s.previous_scale = c.scale;
		if (set_scale(scale, c)) {
			s.current_pad = pad.y;
		}
	}
	else if (!pad.held) {
		if (c.layout.supports_scale(scale) && set_scale(scale, c)) {
			s.previous_scale = scale;
			s.current_pad = pad.y;
		}
	}
	else {
		restore(c);
	}
}

// --- DX7 operators -------------------------------------------------------------------------------

void DxColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	const bind::DxColumnFacts dx = c.port != nullptr ? c.port->dx() : bind::DxColumnFacts{};
	if (!dx.dx) {
		return;
	}
	for (int32_t y = 0; y < kHeight; ++y) {
		const int32_t op = kHeight - 1 - y; // operators 0-5 from the top; the bottom two rows are dark
		gfx::Color colour{};
		if (op < static_cast<int32_t>(dx.operators.size())) {
			switch (dx.operators[op]) {
			case bind::DxOperator::Off:
				colour = gfx::Color{.r = 255, .g = 0, .b = 0};
				break;
			case bind::DxOperator::Carrier:
				colour = gfx::Color{.r = 0, .g = 128, .b = 255};
				break;
			case bind::DxOperator::Modulator:
				colour = gfx::Color{.r = 0, .g = 255, .b = 0};
				break;
			}
		}
		if (dx.flash_row == y) {
			colour = gfx::Color{.r = 255, .g = 255, .b = 255};
		}
		image[y][x] = colour;
	}
}

void DxColumn::pad(const PressedPad& pad, ColumnContext& c) {
	if (pad.active || c.port == nullptr || !c.port->dx().dx) {
		return;
	}
	const int32_t op = kHeight - 1 - pad.y;
	if (c.shift) {
		(void)c.port->open_dx_page(op);
	}
	else {
		c.port->toggle_dx_operator(op);
	}
}

// --- Session macros ------------------------------------------------------------------------------

void SessionColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	const bool flash_on = c.global != nullptr && c.global->clip_arm_flash_on();
	bool armed = false;
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool held =
		    std::ranges::any_of(c.presses, [&](const PressedPad& p) { return p.active && p.x == x && p.y == y; });
		const bind::MacroFact fact = c.macros != nullptr ? c.macros->macro(static_cast<uint8_t>(y)) : bind::MacroFact{};
		const widgets::grid::MacroCell cell = services::macro_cell(fact, flash_on, held);
		image[y][x] = widgets::grid::macro_colour(cell, false, false);
		armed |= widgets::grid::macro_wants_arm_flash(cell);
	}
	if (armed && c.global != nullptr) {
		c.global->flash_play_enable(c.now_ms);
	}
}

bool SessionColumn::vertical(int32_t y, int32_t offset, ColumnContext& c) {
	if (c.port != nullptr) {
		c.port->cycle_macro(static_cast<uint8_t>(y), offset);
	}
	return true;
}

void SessionColumn::pad(const PressedPad& pad, ColumnContext& c) {
	if (!pad.active && c.macros != nullptr) {
		c.macros->activate(static_cast<uint8_t>(pad.y),
		                   bind::MacroPress{.affect_entire = c.affect_entire, .shift = c.shift});
	}
	if (c.global != nullptr) {
		c.global->flash_play_enable(c.now_ms);
	}
}

} // namespace deluge::ui::scenes::keyboard
