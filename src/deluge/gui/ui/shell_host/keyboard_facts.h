#pragma once

/// @file
/// @brief The host's `KeyboardFacts`, and the keyboard's note colours, incoming-note highlights and recording tick
///        square, which the legacy keyboard reads from here too, so each has one copy.

#include "ui/scenes/bind/ports/keyboard_facts.h"
import std.compat;

import deluge.ui.gfx.color;

class Clip;
class InstrumentClip;

namespace deluge::gui::shell_host {

/// @brief The keyboard's reads (`shell_host/keyboard_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::KeyboardFacts& keyboard_facts();

/// @brief The colour @p clip draws @p note (a pitch, or a kit row's index) in on the keyboard.
[[nodiscard]] deluge::ui::gfx::Color keyboard_note_colour(InstrumentClip& clip, int32_t note);

/// @brief Where the recording playhead is on the keyboard's top row while @p clip records.
[[nodiscard]] deluge::ui::scenes::bind::TickSquare keyboard_tick_square(::Clip& clip);

/// @brief Light @p note as incoming MIDI does (its velocity, 0 for off), or a norns grid note; each bumps the
///        keyboard's highlights generation and redraws it.
void highlight_incoming_note(int32_t note, uint8_t value);

void light_norns_note(int32_t note, uint8_t value);

/// @brief The keyboard's highlight arrays, for the legacy layouts that draw them.
[[nodiscard]] std::span<uint8_t, 144> incoming_note_highlights();

[[nodiscard]] std::span<uint8_t, 144> norns_note_highlights();

} // namespace deluge::gui::shell_host
