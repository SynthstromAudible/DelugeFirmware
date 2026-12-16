#pragma once
/// @file
/// @brief The keyboard's pads and the notes they play: the held pads, and the notes a layout turns them into.

#include "music/pitch.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <span>

namespace deluge::ui::scenes::keyboard {

/// @brief How many pads the keyboard follows at once; an eleventh press is not played.
inline constexpr uint8_t kMaxPressedPads = 10;
/// @brief How many notes a layout plays at once (chords included).
inline constexpr uint8_t kMaxActiveNotes = 10;
/// @brief The keyboard's note range: 0 to twelve octaves.
inline constexpr uint8_t kHighestKeyboardNote = music::octave_steps(12);

/// @brief A held pad.
struct PressedPad {
	int32_t x = 0;
	int32_t y = 0;
	uint32_t time_last_press = 0; ///< when it was pressed, on the shell's clock
	bool held = false;            ///< pressed long enough to count as held (a column's momentary use)
	bool active = false;          ///< down now
	bool dead = false;            ///< its column's function changed under it: it does nothing until released
};

/// @brief Mark the held pad at (@p x, @p y) among @p pressed dead: it does nothing more until released.
inline void kill_pad(std::span<PressedPad> pressed, int32_t x, int32_t y) {
	for (PressedPad& p : pressed) {
		if (p.active && p.x == x && p.y == y) {
			p.dead = true;
			return;
		}
	}
}

/// @brief A note a layout plays.
struct NoteState {
	uint8_t note = 0;
	uint8_t activation_count = 0; ///< bumped when another pad plays the same note again: a retrigger
	uint8_t velocity = 0;
	std::array<int16_t, 3> mpe{};
	bool generated = false; ///< added by a chord, not pressed
};

/// @brief The notes a layout plays.
struct NotesState {
	std::bitset<kHighestKeyboardNote> states{};
	std::array<NoteState, kMaxActiveNotes> notes{};
	uint8_t count = 0;

	/// @brief Play @p note at @p velocity: a note already playing is retriggered, an eleventh is refused.
	/// @return Its index, or `count` when refused.
	uint8_t enable(uint8_t note, uint8_t velocity, bool generated = false) {
		if (note >= kHighestKeyboardNote) {
			return count;
		}
		if (enabled(note)) {
			for (uint8_t i = 0; i < notes.size(); ++i) {
				if (notes[i].note == note) {
					notes[i].activation_count++;
					return i;
				}
			}
		}
		if (count == kMaxActiveNotes) {
			return count;
		}
		const uint8_t i = count++;
		notes[i] = NoteState{.note = note, .velocity = velocity, .generated = generated};
		states[note] = true;
		return i;
	}
	[[nodiscard]] bool enabled(uint8_t note) const { return note < kHighestKeyboardNote && states[note]; }
};

} // namespace deluge::ui::scenes::keyboard
