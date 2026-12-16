#pragma once
/// @file
/// @brief The keyboard's note grids: isomorphic, in-key, piano and norns.

#include "gui/l10n/strings.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstdint>
#include <span>

namespace deluge::ui::scenes::keyboard {

/// @brief Rows a fixed interval apart, every semitone along a row.
class IsomorphicLayout final : public Layout {
public:
	static constexpr int32_t kMinRowInterval = 1;
	static constexpr int32_t kMaxRowInterval = 16;
	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t offset) override;
	void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) override;
	void precalculate() override;
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_ISOMORPHIC; }
	[[nodiscard]] bool supports_instrument() const override { return true; }

private:
	void offset_pads(int32_t offset, bool shift);
	[[nodiscard]] int32_t note_at(int32_t x, int32_t y) const {
		return state().isomorphic.scroll_offset + x + y * state().isomorphic.row_interval;
	}
	std::array<RGB, kHeight * kMaxRowInterval + kWidth> colours_{};
};

/// @brief The scale's notes only, rows a number of scale steps apart.
class InKeyLayout final : public Layout {
public:
	static constexpr int32_t kMinRowInterval = 1;
	static constexpr int32_t kMaxRowInterval = 16;
	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t offset) override;
	void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) override;
	void precalculate() override;
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_IN_KEY; }
	[[nodiscard]] bool supports_instrument() const override { return true; }
	[[nodiscard]] RequiredScaleMode required_scale_mode() const override { return RequiredScaleMode::Enabled; }

private:
	void offset_pads(int32_t offset, bool shift);
	[[nodiscard]] int32_t pad_index_at(int32_t x, int32_t y) const {
		return state().in_key.scroll_offset + x + y * state().in_key.row_interval;
	}
	[[nodiscard]] int32_t note_from_pad_index(int32_t pad_index) const;
	[[nodiscard]] int32_t pad_index_from_note(int32_t note) const;
	std::array<RGB, kHeight * kMaxRowInterval + kWidth> colours_{};
};

/// @brief Two rows to an octave, white keys below black, as a piano's.
class PianoLayout final : public Layout {
public:
	static constexpr int32_t kLowestOctave = 0;      ///< C-2
	static constexpr int32_t kHighestOctave = 9;     ///< the last row's
	static constexpr int32_t kHighestNoteOffset = 7; ///< a horizontal shift of up to an octave; further is vertical
	static constexpr int32_t kOctaves = 16;          ///< -2 to 13
	static constexpr int32_t kColourStep = 6;        ///< the hue between rows
	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t offset) override;
	void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) override;
	void precalculate() override;
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_PIANO; }
	[[nodiscard]] bool supports_instrument() const override { return true; }

private:
	/// @brief The pad's interval in its octave, 1 to 12; 0 for a pad with no key (between E and F, B and C).
	[[nodiscard]] int32_t interval_at(int32_t x, int32_t y) const;
	[[nodiscard]] int32_t note_at(int32_t x, int32_t y) const;
	std::array<RGB, kOctaves + 1> colours_{};
};

/// @brief A grid a norns script drives over MIDI: each pad a note, lit by the script.
class NornsLayout final : public Layout {
public:
	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t) override {}
	void horizontal(int32_t, bool, std::span<const PressedPad>, bool) override {}
	void precalculate() override {}
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_NORNS; }
	[[nodiscard]] bool supports_instrument() const override { return true; }
	[[nodiscard]] bool has_columns() const override { return false; }
};

} // namespace deluge::ui::scenes::keyboard
