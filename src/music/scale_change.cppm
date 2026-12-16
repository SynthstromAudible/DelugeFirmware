module;

#include <array>
#include <cstdint>
#include <optional>

export module deluge.music:scale_change;

import :key;
import :pitch_class_set;
import :western.letter_mapping;

/// @file
/// @brief A change of scale, and the change each kind of scale change makes: what the song asks for, before any note
///        moves.

export namespace deluge::music {

class ScaleMapper;

/// @brief A change of scale as the steps each degree of the source scale moves.
class ScaleChange {
public:
	/// The steps each degree moves, by degree.
	using Offsets = std::array<int8_t, PitchClassSet::kSize>;

	/// @brief The change from @p source to @p target that moves no degree, or that maps notes by @p letter_mapping
	///        (whose changes leave the offsets unused).
	constexpr ScaleChange(PitchClassSet source, PitchClassSet target,
	                      std::optional<western::LetterMapping> letter_mapping = std::nullopt)
	    : source_(source), target_(target), letter_mapping_(letter_mapping) {}

	/// @brief The change from @p source to @p target moving each degree by @p offsets.
	constexpr ScaleChange(PitchClassSet source, PitchClassSet target, const Offsets& offsets)
	    : source_(source), target_(target), offsets_(offsets) {}

	/// @brief The change moving each degree of @p source by @p offsets; its target is @p source moved.
	[[nodiscard]] static ScaleChange shifting(PitchClassSet source, const Offsets& offsets);

	/// @brief The scale the change applies to.
	[[nodiscard]] constexpr PitchClassSet source() const { return source_; }
	/// @brief The scale it makes.
	[[nodiscard]] constexpr PitchClassSet target() const { return target_; }
	/// @brief If set, notes are mapped by degree letter instead of by scale degree, and the offsets are unused.
	[[nodiscard]] constexpr const std::optional<western::LetterMapping>& letter_mapping() const {
		return letter_mapping_;
	}

	/// @brief The steps degree @p degree moves; degrees past the source's count move 0. Freezes (SC01) past kSize.
	[[nodiscard]] int8_t offset(uint8_t degree) const;
	/// @brief Sets the steps degree @p degree moves to @p by. Freezes (SC01) past kSize, changing nothing.
	void set_offset(uint8_t degree, int8_t by);

	/// @brief @p notes moved by the change: each class of @p notes that is a degree of the source moves by that
	///        degree's offset; one moved out of the octave is dropped. @p notes outside the source are dropped too.
	[[nodiscard]] PitchClassSet apply_to(PitchClassSet notes) const;

	/// @brief Whether no degree moves. With source != target this keeps every note's pitch and changes only the scale
	///        around them. A letter mapping always may move notes.
	[[nodiscard]] bool is_identity() const;

private:
	PitchClassSet source_;
	PitchClassSet target_;
	std::optional<western::LetterMapping> letter_mapping_;
	Offsets offsets_{};
};

/// @return The change that rotates @p mode by @p steps scale steps (either way), so that the note @p steps up becomes
///         the root: each degree's shift, wrapping into the next octave.
[[nodiscard]] ScaleChange mode_rotation(PitchClassSet mode, int32_t steps);

/// @brief An in-key transpose: the mode rotated, then every note and the root shifted by `semitones`.
struct InKeyTranspose {
	ScaleChange change;
	int32_t semitones{};
};

/// @return The in-key transpose by @p steps scale steps of a key whose scale is @p mode.
[[nodiscard]] InKeyTranspose in_key_transpose(PitchClassSet mode, int32_t steps);

/// @return The change that sharpens (@p by > 0) or flattens one degree of @p mode.
[[nodiscard]] ScaleChange degree_change(PitchClassSet mode, uint8_t degree, int8_t by);

/// @brief What a scale-mode song's clips hold, as intervals above the key's root.
struct NotesInUse {
	PitchClassSet anchors; ///< Each note's lineage anchor, where that is in the key: accidentals count as their anchor.
	PitchClassSet pitches; ///< Every note's own pitch, accidentals included.
};

/// @brief The change that sets @p key's scale to @p target.
///
/// Scales of up to seven notes map by degree letter (letter_change), which never refuses. Otherwise (a user scale of
/// more than seven notes) @p mapper maps the anchors in use by index; when the target cannot hold them, or every pitch
/// in use is already in the target (which only a pitch-keeping change leaves), the change keeps every pitch.
/// @param target Intervals above the root; the root is added.
/// @return The change, its target @p target with the root; none when @p mapper refuses.
[[nodiscard]] std::optional<ScaleChange> scale_change_to(const Key& key, PitchClassSet target, NotesInUse in_use,
                                                         ScaleMapper& mapper);

} // namespace deluge::music
