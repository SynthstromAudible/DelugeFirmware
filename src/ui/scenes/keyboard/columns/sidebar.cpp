#include "ui/scenes/keyboard/columns/sidebar.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/keyboard_state.h"
#include "ui/scenes/keyboard/columns/columns.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstdint>
#include <span>
#include <utility>

namespace deluge::ui::scenes::keyboard {

namespace {

using project::KeyboardColumn;

constexpr int32_t kFunctions = std::to_underlying(KeyboardColumn::Session) + 1;

/// @brief Each function's name, as the popup on a change shows it.
constexpr std::array<l10n::String, kFunctions> kFunctionNames{
    l10n::String::STRING_FOR_COLUMN_VELOCITY,  l10n::String::STRING_FOR_COLUMN_MOD,
    l10n::String::STRING_FOR_COLUMN_CHORD,     l10n::String::STRING_FOR_COLUMN_SONG_CHORD_MEM,
    l10n::String::STRING_FOR_COLUMN_CHORD_MEM, l10n::String::STRING_FOR_COLUMN_SCALE_MODE,
    l10n::String::STRING_FOR_COLUMN_DX,        l10n::String::STRING_FOR_COLUMN_SESSION,
};

} // namespace

ColumnContext Sidebar::column_context(Layout& layout, std::span<const PressedPad> presses) const {
	return ColumnContext{
	    .state = b_.state->columns,
	    .layout = layout,
	    .port = b_.port,
	    .edits = b_.edits,
	    .macros = b_.macros,
	    .global = b_.global,
	    .presses = presses,
	    .scale = b_.scale,
	    .shift = b_.shift,
	    .affect_entire = b_.affect_entire,
	    .velocity_glide = b_.settings.velocity_glide,
	    .modwheel_glide = b_.settings.modwheel_glide,
	    .now_ms = b_.now_ms,
	};
}

Column& Sidebar::column(KeyboardColumn function) {
	switch (function) {
	case KeyboardColumn::Velocity:
		return velocity_;
	case KeyboardColumn::Mod:
		return mod_;
	case KeyboardColumn::Chord:
		return chord_;
	case KeyboardColumn::SongChordMem:
		return song_chord_mem_;
	case KeyboardColumn::ChordMem:
		return chord_mem_;
	case KeyboardColumn::ScaleMode:
		return scale_mode_;
	case KeyboardColumn::Dx:
		return dx_;
	case KeyboardColumn::Session:
		return session_;
	}
	return velocity_; // a song can carry any byte
}

KeyboardColumn Sidebar::step(KeyboardColumn from, KeyboardColumn skip, int32_t offset) const {
	const bool has_dx = b_.port != nullptr && b_.port->dx().dx;
	int32_t out = std::to_underlying(from);
	for (int32_t tries = 0; tries < kFunctions; ++tries) {
		out = ((out + (offset > 0 ? 1 : -1)) % kFunctions + kFunctions) % kFunctions;
		const auto function = static_cast<KeyboardColumn>(out);
		if (function != skip && (has_dx || function != KeyboardColumn::Dx)
		    && (b_.layout == nullptr || b_.layout->allows_column(function))) {
			return function;
		}
	}
	return from;
}

void Sidebar::kill_switch_key(int32_t x) {
	kill_pad(b_.pressed, x, kSwitchRow);
}

void Sidebar::evaluate(std::span<const PressedPad> presses, Layout& layout) {
	left_held_ = -1;
	right_held_ = -1;
	if (b_.state == nullptr) {
		return;
	}
	ColumnContext c = column_context(layout, presses);
	for (const PressedPad& p : presses) {
		if (p.x == kLeft) {
			if (p.active) {
				left_held_ = static_cast<int8_t>(p.y); // the last pressed, when several are
				// The community feature's menu exit: the top-left pad closes a menu open over the view.
				if (p.y == kSwitchRow && b_.settings.sidebar_menu_exit && b_.port != nullptr && b_.port->exit_overlay())
				    [[unlikely]] {
					kill_switch_key(kLeft);
					continue;
				}
			}
			if (!p.dead) {
				column(b_.state->columns.left).pad(p, c);
			}
		}
		else if (p.x == kRight) {
			if (p.active) {
				right_held_ = static_cast<int8_t>(p.y);
			}
			if (!p.dead) {
				column(b_.state->columns.right).pad(p, c);
			}
		}
	}
}

bool Sidebar::vertical(int32_t offset) {
	if (b_.state == nullptr || b_.layout == nullptr) {
		return false;
	}
	ColumnContext c = column_context(*b_.layout, b_.pressed);
	if (left_held_ != -1) {
		return column(b_.state->columns.left).vertical(left_held_, offset, c);
	}
	if (right_held_ != -1) {
		return column(b_.state->columns.right).vertical(right_held_, offset, c);
	}
	return false;
}

bool Sidebar::horizontal(int32_t offset, bool shift) {
	(void)shift;
	if (b_.state == nullptr || b_.layout == nullptr || offset == 0) {
		return false;
	}
	project::KeyboardColumnsState& s = b_.state->columns;
	ColumnContext c = column_context(*b_.layout, b_.pressed);
	if (left_held_ == kSwitchRow) {
		column(s.left).leave(c);
		s.left = step(s.left, s.right, offset);
		deluge::base::notify::notice_string(std::to_underlying(kFunctionNames[std::to_underlying(s.left)]));
		kill_switch_key(kLeft);
		return true;
	}
	if (right_held_ == kSwitchRow) {
		column(s.right).leave(c);
		s.right = step(s.right, s.left, offset);
		deluge::base::notify::notice_string(std::to_underlying(kFunctionNames[std::to_underlying(s.right)]));
		s.right_set_at_runtime = true;
		kill_switch_key(kRight);
		return true;
	}
	return false;
}

void Sidebar::render(PadImage& image, Layout& layout) {
	if (b_.state == nullptr) {
		return;
	}
	ColumnContext c = column_context(layout, b_.pressed);
	column(b_.state->columns.left).render(image, kLeft, c);
	column(b_.state->columns.right).render(image, kRight, c);
}

void Sidebar::instrument_changed(bool synth, bool dx) {
	if (b_.state == nullptr || !synth) {
		return;
	}
	project::KeyboardColumnsState& s = b_.state->columns;
	if (!dx) {
		if (s.right == KeyboardColumn::Dx) {
			s.right_set_at_runtime = false;
			s.right = step(s.right, s.left, 1);
		}
		else if (s.left == KeyboardColumn::Dx) {
			s.left = step(s.left, s.right, 1);
		}
		return;
	}
	if (s.left != KeyboardColumn::Dx && s.right != KeyboardColumn::Dx && !s.right_set_at_runtime) {
		s.right = KeyboardColumn::Dx;
	}
}

} // namespace deluge::ui::scenes::keyboard
