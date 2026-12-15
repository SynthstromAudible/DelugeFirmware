#pragma once

#include "music/musical_key.h"

#include <cstdint>

namespace deluge::music {

/// @brief How a key writes its black keys.
enum class Spelling : uint8_t {
	Sharps,
	Flats,
};

/// @brief Whether @p key is written with flats.
///
/// Flats when the key's relative major is F, B♭, E♭, A♭ or D♭; sharps otherwise, C and F♯/G♭ included. A scale that is
/// no mode of the major scale takes the relative major of its root when it is major-ish (PitchClassSet::majorness), or
/// of its root + 3 when minor-ish.
/// @param key The key; its root may lie outside 0..11.
[[nodiscard]] bool prefers_flats(const MusicalKey& key);

/// @return @p key's spelling.
[[nodiscard]] inline Spelling spelling_of(const MusicalKey& key) {
	return prefers_flats(key) ? Spelling::Flats : Spelling::Sharps;
}

/// @return Whether @p note, in any octave, is a note of @p key's scale.
[[nodiscard]] bool is_in_key(const MusicalKey& key, int32_t note);

/// @brief The in-key note an out-of-key note is shown on.
/// @return @p note if it is in @p key; else the nearest in-key note below it (Sharps) or above it (Flats).
[[nodiscard]] int32_t accidental_anchor(const MusicalKey& key, int32_t note, Spelling spelling);

/// @brief A key with its spelling worked out once, for code that asks about many notes.
struct SpelledKey {
	explicit SpelledKey(const MusicalKey& key_) : key(key_), spelling(spelling_of(key_)) {}

	/// @return The in-key note @p note is displayed on (accidental_anchor in this key's spelling).
	[[nodiscard]] int32_t display_anchor(int32_t note) const { return accidental_anchor(key, note, spelling); }
	[[nodiscard]] bool flats() const { return spelling == Spelling::Flats; }

	MusicalKey key;
	Spelling spelling;
};

} // namespace deluge::music
