#pragma once
/// @file
/// @brief The keyboard's two chord layouts: the chord keyboard (chords built on the scale's degrees) and the chord
///        library (any chord on any root).

#include "gui/l10n/strings.h"
#include "music/pitch.h"
#include "music/scales.h"
#include "music/western/chords.h"
#include "music/western/spelling.h"
#include "project/keyboard_state.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::keyboard {

/// @brief A chord on each scale degree. In row mode each row is a degree and the columns its chord's notes spread
///        over the octaves; in column mode each column is a degree and the rows the chords its quality offers.
class ChordKeyboardLayout final : public Layout {
public:
	enum class Mode : uint8_t { Row, Column };
	/// @brief The columns that play chords; the two right of them switch the mode.
	static constexpr int32_t kChordColumns = 14;

	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t offset) override;
	void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) override;
	void precalculate() override;
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_CHORD_KEYBOARD; }
	[[nodiscard]] bool supports_instrument() const override { return true; }
	[[nodiscard]] RequiredScaleMode required_scale_mode() const override { return RequiredScaleMode::Disabled; }
	[[nodiscard]] bool supports_scale(music::ScaleChoice scale) const override;
	[[nodiscard]] bool allows_column(project::KeyboardColumn column) const override {
		return column != project::KeyboardColumn::Chord;
	}

	Mode mode = Mode::Column;

private:
	void evaluate_row(const PressedPad& pad);
	void evaluate_column(const PressedPad& pad);
	void control_pad(int32_t x, int32_t y);
	void offset_pads(int32_t offset, bool shift);
	[[nodiscard]] int32_t row_note(int32_t x, int32_t y, int32_t root) const;

	std::optional<music::ScaleChoice> last_scale_; ///< the last scale the layout played in
	std::array<music::western::ChordQuality, music::kStepsPerOctave + kHeight + kWidth> qualities_{};
};

/// @brief The chord library: each row a chord, each column a root a semitone apart.
class ChordLibraryLayout final : public Layout {
public:
	/// @brief The library's pages of eight rows, for the page colours outside scale mode.
	static constexpr int32_t kPages = (music::western::kChordLibrarySize + kHeight - 1) / kHeight;

	void evaluate(std::span<const PressedPad> presses) override;
	void vertical(int32_t offset) override;
	void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) override;
	void precalculate() override;
	void render(PadImage& image) override;
	[[nodiscard]] l10n::String name() const override { return l10n::String::STRING_FOR_KEYBOARD_LAYOUT_CHORD_LIBRARY; }
	[[nodiscard]] bool supports_instrument() const override { return true; }
	[[nodiscard]] bool allows_column(project::KeyboardColumn column) const override {
		return column != project::KeyboardColumn::Chord;
	}

private:
	[[nodiscard]] int32_t root_at(int32_t x) const {
		return static_cast<uint8_t>(state().chord_library.note_offset + x);
	}
	[[nodiscard]] int32_t chord_at(int32_t y) const { return state().chord_library.chord_row_offset + y; }

	std::array<RGB, music::kStepsPerOctave> colours_{};
	std::array<RGB, kPages> page_colours_{};
	/// @brief Whether the first visit has moved the roots onto the song's key (once a boot, as legacy).
	bool rooted_ = false;
};

/// @brief "C#3": the popup a melodic pad's own note shows, its octave counted so MIDI note 60 is C3.
void note_popup(int32_t note, music::western::Spelling spelling);
/// @brief A popup of the pitch class of @p root (0-11), without an octave: the root SCALE + SELECT chooses.
void root_popup(int32_t root, music::western::Spelling spelling);

/// @brief "C#M7", or "C#M7 - SO WHAT" for a named voicing, in the song's spelling: the popup a chord press shows.
void chord_popup(int32_t root, std::string_view chord, std::string_view voicing, music::western::Spelling spelling);

} // namespace deluge::ui::scenes::keyboard
