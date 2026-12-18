module;

export module deluge.music.core:scale_change;
import std.compat;

import :pitch;
import :pitch_class_set;

/// @file
/// @brief A change of scale by scale degree, and the changes the song's scale gestures make.

export namespace deluge::music {

/// @brief A change of scale as the steps each degree of the source scale moves.
class ScaleChange {
public:
	/// The steps each degree moves, by degree.
	using Offsets = std::array<int8_t, PitchClassSet::kSize>;

	/// @brief The change from @p source to @p target that moves no degree: every note keeps its pitch.
	constexpr ScaleChange(PitchClassSet source, PitchClassSet target) : source_(source), target_(target) {}

	/// @brief The change from @p source to @p target moving each degree by @p offsets.
	constexpr ScaleChange(PitchClassSet source, PitchClassSet target, const Offsets& offsets)
	    : source_(source), target_(target), offsets_(offsets) {}

	/// @brief The change moving each degree of @p source by @p offsets; its target is @p source moved.
	[[nodiscard]] static ScaleChange shifting(PitchClassSet source, const Offsets& offsets);

	/// @brief The scale the change applies to.
	[[nodiscard]] constexpr PitchClassSet source() const { return source_; }
	/// @brief The scale it makes.
	[[nodiscard]] constexpr PitchClassSet target() const { return target_; }

	/// @brief The steps degree @p degree moves; degrees past the source's count move 0. Freezes (SC01) past kSize.
	[[nodiscard]] int8_t offset(uint8_t degree) const;
	/// @brief Sets the steps degree @p degree moves to @p by. Freezes (SC01) past kSize, changing nothing.
	void set_offset(uint8_t degree, int8_t by);

	/// @brief @p notes moved by the change: each class of @p notes that is a degree of the source moves by that
	///        degree's offset; one moved out of the octave is dropped. @p notes outside the source are dropped too.
	[[nodiscard]] PitchClassSet apply_to(PitchClassSet notes) const;

	/// @brief Whether no degree moves. With source != target this keeps every note's pitch and changes only the scale
	///        around them.
	[[nodiscard]] bool is_identity() const;

private:
	PitchClassSet source_;
	PitchClassSet target_;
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

} // namespace deluge::music
