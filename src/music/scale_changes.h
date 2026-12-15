#pragma once

#include "music/musical_key.h"
#include "music/pitch_class_set.h"
#include "music/scale_change.h"
#include "music/scale_mapper.h"

#include <cstdint>
#include <optional>

/// @file
/// @brief The ScaleChange each kind of scale change makes: what the song asks for, before any note moves.

namespace deluge::music {

/// @return The change that rotates @p mode by @p steps scale steps (either way), so that the note @p steps up becomes
///         the root: each degree's shift, wrapping into the next octave.
[[nodiscard]] ScaleChange mode_rotation(PitchClassSet mode, int32_t steps);

/// @brief An in-key transpose: the mode rotated, then every note and the root shifted by `semitones`.
struct InKeyTranspose {
	ScaleChange change;
	int32_t semitones;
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
[[nodiscard]] std::optional<ScaleChange> scale_change_to(const MusicalKey& key, PitchClassSet target, NotesInUse in_use,
                                                         ScaleMapper& mapper);

} // namespace deluge::music
