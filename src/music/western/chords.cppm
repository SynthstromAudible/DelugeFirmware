module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

export module deluge.music:western.chords;

import :pitch_class_set;

/// @file
/// @brief The chords the keyboard plays: the chord library's 33 in order, the chord keyboard's ten per quality, each
///        with up to four voicings, and the quality a set of scale degrees makes.

export namespace deluge::music::western {

/// @brief What a chord built on a scale degree is: what the chord keyboard picks its row of chords by.
enum class ChordQuality : uint8_t { Major, Minor, Diminished, Augmented, Dominant, Other };

inline constexpr size_t kChordVoicingNotes = 7;
inline constexpr size_t kChordVoicings = 4;
inline constexpr size_t kChordLibrarySize = 33;
inline constexpr size_t kChordsPerQuality = 10;

/// @brief One way to play a chord: each place's note as semitones above the root (nothing for a place that plays no
///        note), and the name it adds to the chord's, if any.
struct ChordVoicing {
	std::array<std::optional<int8_t>, kChordVoicingNotes> offsets{};
	std::string_view name;
	/// @brief A voicing slot the chord does not fill: no place plays a note.
	[[nodiscard]] constexpr bool empty() const {
		return std::ranges::none_of(offsets, [](const std::optional<int8_t>& o) { return o.has_value(); });
	}
};

/// @brief A chord: its name, its degrees in an octave, and its voicings, the first the plainest.
struct Chord {
	std::string_view name; ///< "M7", "-9" + the display's flat + "5"
	uint16_t interval_bits = 0;
	std::array<ChordVoicing, kChordVoicings> voicings{};
	[[nodiscard]] constexpr PitchClassSet intervals() const { return PitchClassSet::from_bits(interval_bits); }
};

/// @brief The quality of a chord with @p notes' degrees: dominant before major, and other for fewer than three notes.
[[nodiscard]] ChordQuality chord_quality(PitchClassSet notes);

/// @brief The chord library's chords, in the order its rows list them (the empty chord first).
[[nodiscard]] std::span<const Chord, kChordLibrarySize> chord_library();

/// @brief The chord keyboard's chords for @p quality, in the order its rows list them (the empty chord fills a row a
///        quality has no chord for).
[[nodiscard]] std::span<const Chord, kChordsPerQuality> chords_of(ChordQuality quality);

/// @brief @p chord's voicing @p offset steps from its first. Past its last voicing, the last; a step with no voicing
///        falls back to the one before it; a chord with none at all, the empty chord's.
[[nodiscard]] const ChordVoicing& chord_voicing(const Chord& chord, int8_t offset);

} // namespace deluge::music::western
