#pragma once
import std.compat;

import deluge.music.western;

namespace deluge {
std::expected<char*, std::errc> to_chars(char* first, char* last, float value, int precision);
} // namespace deluge

namespace deluge::string {

/// @brief convert an integer into a string, left-padding with '0's
std::string fromInt(int32_t number, size_t min_num_digits = 1);
std::string fromFloat(float number, int32_t precision);
std::string fromSlot(int32_t slot, int32_t sub_slot, size_t min_num_digits = 1);
/// @param spelling Sharps or flats for a black key: the song's (songSpelling()) wherever a song's note is named.
std::string fromNoteCode(int32_t noteCode, size_t* getLengthWithoutDot = nullptr, bool appendOctaveNo = true,
                         deluge::music::western::Spelling spelling = deluge::music::western::Spelling::Sharps);

/// @brief A note's name as a file name holds it: a flat is a plain 'b' (C#, Db), not the display's flat glyph, which a
/// computer shows as another letter.
/// @param spelling Sharps or flats for a black key: the song's.
/// @param appendOctave Whether the octave follows the name (Db3), as `fromNoteCode` appends it.
std::string noteNameForFileName(int32_t noteCode, deluge::music::western::Spelling spelling, bool appendOctave);

} // namespace deluge::string
