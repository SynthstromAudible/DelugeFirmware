module;

export module deluge.music.core:pitch;
import std.compat;

/// @file
/// @brief Notes, pitch classes and octaves: the one place that says how many steps an octave has.
///
/// A note is a step number in the tuning (today 12-EDO, where a step is a semitone and note numbers are MIDI
/// numbers). A pitch class is a note's step within its octave, 0 to kStepsPerOctave - 1. Code that reasons about
/// octaves of notes goes through these helpers rather than writing the octave's size itself, so that a later tuning
/// changes this file and not its callers.

export namespace deluge::music {

/// @brief The number of steps in an octave: 12, the 12-EDO tuning's semitones.
inline constexpr uint8_t kStepsPerOctave = 12;

/// @brief A note's pitch class: its step within its octave, 0 to kStepsPerOctave - 1.
/// @param note A note. A note below 0 takes the class it would have counting down, so -1 is the top step.
/// @return The pitch class.
[[nodiscard]] constexpr uint8_t pitch_class(int32_t note) {
	return static_cast<uint8_t>(((note % kStepsPerOctave) + kStepsPerOctave) % kStepsPerOctave);
}

/// @brief The octave a note lies in, counted from the octave holding note 0: the floor of the note over the octave.
/// @param note A note.
/// @return The octave; -1 for notes -1 down to -kStepsPerOctave. Every int32_t note has one: the quotient truncates
///         toward zero and steps down one for a note below a multiple of the octave, with no subtraction to overflow.
[[nodiscard]] constexpr int32_t octave_of(int32_t note) {
	return (note / kStepsPerOctave) - ((note % kStepsPerOctave) < 0 ? 1 : 0);
}

/// @brief The note in octave @p octave with pitch class @p pitch_class: the inverse of octave_of() and pitch_class().
/// @param octave The octave, as octave_of() counts it.
/// @param pitch_class The pitch class, 0 to kStepsPerOctave - 1.
/// @return The note.
[[nodiscard]] constexpr int32_t note_from(int32_t octave, uint8_t pitch_class) {
	return (octave * kStepsPerOctave) + pitch_class;
}

/// @brief A note moved by whole octaves.
/// @param note The note.
/// @param octaves The octaves to move it by; negative moves it down.
/// @return The moved note.
[[nodiscard]] constexpr int32_t shift_octaves(int32_t note, int32_t octaves) {
	return note + (octaves * kStepsPerOctave);
}

/// @brief The number of steps in @p octaves octaves: an octave count as a note interval.
/// @param octaves The octaves.
/// @return The steps.
[[nodiscard]] constexpr int32_t octave_steps(int32_t octaves) {
	return octaves * kStepsPerOctave;
}

/// @brief Whether two notes have the same pitch class (they differ by whole octaves).
/// @param a A note.
/// @param b A note.
/// @return True if @p a and @p b differ by a multiple of the octave.
[[nodiscard]] constexpr bool same_pitch_class(int32_t a, int32_t b) {
	return (a - b) % kStepsPerOctave == 0;
}

/// @brief A direction to step a note or a choice in.
enum class Direction : uint8_t {
	Down, ///< towards lower notes, or the previous choice
	Up,   ///< towards higher notes, or the next choice
};

/// @brief Whether stepping a note stays within its octave.
enum class Wrap : uint8_t {
	None,   ///< the note may leave its octave
	Octave, ///< the note wraps around within its octave
};

} // namespace deluge::music
