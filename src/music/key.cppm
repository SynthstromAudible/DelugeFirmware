module;

#include <cstdint>
#include <optional>

export module deluge.music:key;

import :pitch;
import :pitch_class_set;
import :scales;

export namespace deluge::music {

/// @brief A key: a root note and its mode, the pitch classes above the root that are in the key.
///
/// The mode always holds the root's class, 0. A note's scale position counts only the notes in the key, from the
/// root (position root is the root itself): it is what a grid in key mode shows on one row per position.
struct Key {
	PitchClassSet mode{0};
	int16_t root{0};

	/// @brief The steps from the root's class up to @p note's class, 0 to 11.
	[[nodiscard]] uint8_t interval_of(int32_t note) const;

	/// @brief @p note's degree in the mode, or nothing for a note not in the key.
	[[nodiscard]] std::optional<uint8_t> degree_of(int32_t note) const;

	/// @brief @p note's scale position; a note outside the key takes the position of the highest key note below it.
	[[nodiscard]] int32_t scale_position(int32_t note) const;

	/// @brief The key note at scale position @p position.
	[[nodiscard]] int32_t note_at(int32_t position) const;

	/// @brief @p note snapped down into the key, then moved one degree in @p direction; with Wrap::Octave the degree
	/// wraps within the note's octave above the root instead of crossing it.
	[[nodiscard]] int32_t step_in_key(int32_t note, Direction direction, Wrap wrap) const;

	/// @brief @p note moved one step in @p direction; with Wrap::Octave it wraps within its octave above the root.
	[[nodiscard]] int32_t step_chromatic(int32_t note, Direction direction, Wrap wrap) const;

	/// @brief Whether the mode note at @p position_in_octave may move by @p offset (±1) without meeting another.
	[[nodiscard]] bool can_shift_mode_note(int16_t position_in_octave, int8_t offset) const;

	/// @brief The scale of @p registry whose steps are this mode, if any.
	[[nodiscard]] constexpr std::optional<ScaleId> scale_in(const ScaleRegistry& registry) const {
		return registry.match(mode);
	}

	/// @brief This key's scale among the built-ins, or the user scale when its mode is none of them.
	[[nodiscard]] ScaleChoice scale_choice() const;

	[[nodiscard]] bool operator==(const Key&) const = default;
};

} // namespace deluge::music
