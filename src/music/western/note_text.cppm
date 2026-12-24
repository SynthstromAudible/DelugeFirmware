module;

export module deluge.music.western:note_text;
import std.compat;
import deluge.base.contract;
import deluge.base.text.number_format;
import :note_names;
import :spelling;

/// @file
/// @brief A note's name as text: the letter, the sign on a black key, then the octave, as a screen or a file name
///        writes it.

export namespace deluge::music::western {

/// @brief How a note's name is written.
struct NoteTextStyle {
	char flat_sign = 'b'; ///< the sign after a flat's letter: 'b' as plain text and file names write it; the display
	                      ///< font's flat glyph on a screen
	bool octave = true;   ///< whether the octave number follows the name ("C#3" or "C#")
};

/// @brief A buffer of this size holds any note's text and its terminator ("F#-178956973").
inline constexpr std::size_t kNoteTextSize = 16;

/// @brief A buffer of this size holds a note's name without its octave, and its terminator ("C#").
inline constexpr std::size_t kNoteNameTextSize = 3;

/// @brief @p note's name: the letter, '#' or @p style's flat sign on a black key as @p spelling spells it, then the
///        octave unless @p style leaves it off (middle C, note 60, is "C3"), written into @p out with a terminator.
/// @pre @p out holds at least kNoteTextSize characters, or kNoteNameTextSize when @p style leaves the octave off.
/// @return The text, without the terminator.
[[nodiscard]] constexpr std::string_view note_text(std::span<char> out, int32_t note, Spelling spelling,
                                                   NoteTextStyle style) {
	contract::expects(out.size() >= (style.octave ? kNoteTextSize : kNoteNameTextSize));
	const NoteName name = note_name(note, spelling == Spelling::Sharps);
	std::size_t length = 0;
	out[length++] = name.letter;
	if (name.accidental == Accidental::Sharp) {
		out[length++] = '#';
	}
	else if (name.accidental == Accidental::Flat) {
		out[length++] = style.flat_sign;
	}
	if (style.octave) {
		length += base::text::format_int(out.subspan(length), name.octave).size();
	}
	out[length] = '\0';
	return {out.data(), length};
}

} // namespace deluge::music::western
