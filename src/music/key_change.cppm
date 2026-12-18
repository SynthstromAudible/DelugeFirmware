module;

export module deluge.music:key_change;
import std.compat;

import :key;
import :pitch_class_set;
import :scale_change;
import :scale_mapper;
import :western.letter_mapping;

/// @file
/// @brief A change of a key's scale as its notes follow it, and the change a new scale asks for.

export namespace deluge::music {

/// @brief A change of a key's scale: notes move by scale degree, or by degree letter.
using KeyChange = std::variant<ScaleChange, western::LetterChange>;

/// @return The scale @p change applies to.
[[nodiscard]] constexpr PitchClassSet source_scale(const KeyChange& change) {
	return std::visit([](const auto& by) { return by.source(); }, change);
}

/// @return The scale @p change makes.
[[nodiscard]] constexpr PitchClassSet target_scale(const KeyChange& change) {
	return std::visit([](const auto& by) { return by.target(); }, change);
}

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
[[nodiscard]] std::optional<KeyChange> scale_change_to(const Key& key, PitchClassSet target, NotesInUse in_use,
                                                       ScaleMapper& mapper);

} // namespace deluge::music
