#pragma once
/// @file
/// @brief What a melodic or kit clip keeps of its keyboard view: the layout it shows, each layout's scroll and spacing,
///        and the two sidebar columns with what each holds (velocity, mod wheel, chord, the chord memories, the
///        scale pads). Saved with the clip; changing it files no undo step.
///
/// Plain data: no behaviour and no pointers, so a copy (a cloned clip's) is the clip's own. The keyboard draws and
/// plays from it; the clip's file form reads and writes it.

#include "music/pitch.h"
#include "music/scales.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace deluge::project {

/// @brief The keyboard's layouts, in the order the layout cycle takes them (the values the song file stores).
enum class KeyboardLayout : uint8_t { Isomorphic, InKey, Piano, Chord, ChordLibrary, Drums, Norns };

/// @brief What a sidebar column does, in the order its function cycle takes them.
enum class KeyboardColumn : int8_t { Velocity, Mod, Chord, SongChordMem, ChordMem, ScaleMode, Dx, Session };

/// @brief A velocity or mod value as the columns keep it: 0-127 in the top byte.
inline constexpr uint32_t kKeyboardColumnValueShift = 24;
/// @brief How many chord memory slots a clip keeps, and notes in each.
inline constexpr size_t kChordMemSlots = 8;
inline constexpr size_t kChordMemNotes = 10;
/// @brief The notes a chord column chord adds above its root.
inline constexpr size_t kChordColumnNotes = 4;
/// @brief The chords the chord library lists.
inline constexpr size_t kChordLibraryChords = 33;

struct KeyboardIsomorphicState {
	int32_t scroll_offset = 60 - 2 * 5; ///< the bottom-left pad's note: C3 two rows of fourths down
	int32_t row_interval = 5;
	bool operator==(const KeyboardIsomorphicState&) const = default;
};
struct KeyboardDrumsState {
	int32_t scroll_offset = 0;
	int32_t zoom_level = 8;
	bool operator==(const KeyboardDrumsState&) const = default;
};
struct KeyboardInKeyState {
	int32_t scroll_offset = 7 * 3; ///< seven-note scales, three octaves up: C1 on the first pad
	int32_t row_interval = 3;
	bool operator==(const KeyboardInKeyState&) const = default;
};
struct KeyboardPianoState {
	int32_t scroll_offset = 3; ///< the octave, 0 two below C
	int32_t note_offset = 0;
	bool operator==(const KeyboardPianoState&) const = default;
};
struct KeyboardChordState {
	int32_t note_offset = music::octave_steps(4);
	int32_t mod_offset = 0;
	int32_t scale_offset = 0;
	bool auto_voice_leading = false;
	bool operator==(const KeyboardChordState&) const = default;
};
struct KeyboardChordLibraryState {
	int32_t row_interval = music::kStepsPerOctave;
	int32_t scroll_offset = 0;
	int32_t note_offset = music::octave_steps(4);
	int32_t row_colour_multiplier = 5;
	std::array<int8_t, kChordLibraryChords> voicing_offset{}; ///< each chord's voicing, moved from its first
	uint8_t chord_row_offset = 0;
	bool operator==(const KeyboardChordLibraryState&) const = default;
};

struct VelocityColumnState {
	uint32_t stored = 64u << kKeyboardColumnValueShift; ///< the latched velocity
	uint32_t display = 64u << kKeyboardColumnValueShift;
	uint32_t min = 15u << kKeyboardColumnValueShift;  ///< the bottom pad's velocity (a vertical turn on it moves it)
	uint32_t max = 127u << kKeyboardColumnValueShift; ///< the top pad's
	bool operator==(const VelocityColumnState&) const = default;
};
struct ModColumnState {
	uint32_t stored = 0;
	uint32_t display = 0;
	uint32_t min = 0;
	uint32_t max = 127u << kKeyboardColumnValueShift;
	bool operator==(const ModColumnState&) const = default;
};
struct ChordColumnState {
	std::array<uint8_t, kChordColumnNotes> semitone_offsets{};
	uint8_t active_chord = 0; ///< 0 for none, then fifth, sus2, minor, major, sus4, minor 7, dominant 7, major 7
	uint8_t default_chord = 0;
	bool operator==(const ChordColumnState&) const = default;
};
struct ChordMemColumnState {
	std::array<uint8_t, kChordMemSlots> note_count{};
	std::array<std::array<uint8_t, kChordMemNotes>, kChordMemSlots> notes{};
	uint8_t active = 0xFF; ///< the slot playing, 0xFF for none
	bool operator==(const ChordMemColumnState&) const = default;
};
struct SongChordMemColumnState {
	uint8_t active = 0xFF;
	bool operator==(const SongChordMemColumnState&) const = default;
};
struct ScaleModeColumnState {
	int32_t current_pad = -1;
	std::optional<music::ScaleChoice> previous_scale;
	std::array<music::ScaleChoice, 8> scales{music::built_in_scale("major"),   music::built_in_scale("minor"),
	                                         music::built_in_scale("dorian"),  music::built_in_scale("phrygian"),
	                                         music::built_in_scale("lydian"),  music::built_in_scale("mixolydian"),
	                                         music::built_in_scale("locrian"), music::built_in_scale("melodicMinor")};
	bool operator==(const ScaleModeColumnState&) const = default;
};

/// @brief The two sidebar columns: what each column function keeps, and which function each side shows.
struct KeyboardColumnsState {
	VelocityColumnState velocity;
	ModColumnState mod;
	ChordColumnState chord;
	SongChordMemColumnState song_chord_mem;
	ChordMemColumnState chord_mem;
	ScaleModeColumnState scale_mode;
	KeyboardColumn left = KeyboardColumn::Velocity;
	KeyboardColumn last_left = KeyboardColumn::Velocity; ///< the left function a temporary change returns to
	KeyboardColumn right = KeyboardColumn::Mod;
	bool right_set_at_runtime = false; ///< the user chose the right column (a DX synth leaves it alone)
	bool operator==(const KeyboardColumnsState&) const = default;
};

/// @brief A clip's keyboard state.
struct KeyboardState {
	KeyboardLayout layout = KeyboardLayout::Isomorphic; ///< a new clip's is the device's default (`InstrumentClip`)
	KeyboardIsomorphicState isomorphic;
	KeyboardDrumsState drums;
	KeyboardInKeyState in_key;
	KeyboardPianoState piano;
	KeyboardChordState chord;
	KeyboardChordLibraryState chord_library;
	KeyboardColumnsState columns;
	bool operator==(const KeyboardState&) const = default;
};

} // namespace deluge::project
