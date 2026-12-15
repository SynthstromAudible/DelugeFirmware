#pragma once

#include "music/letter_mapping.h"
#include "music/pitch_class_set.h"

#include <array>
#include <cstdint>
#include <optional>

namespace deluge::music {

/// @brief A change of scale as the steps each degree of the source scale moves.
struct ScaleChange {
	PitchClassSet source; ///< the scale the change applies to
	PitchClassSet target; ///< the scale it makes
	/// If set, notes are mapped by degree letter instead of by scale degree, and the offsets are unused.
	std::optional<LetterMapping> letter_mapping;
	/// The steps each degree of @ref source moves; degrees past the source's count are 0.
	std::array<int8_t, PitchClassSet::kSize> offsets{};

	/// @brief @p notes moved by the change: each class of @p notes that is a degree of @ref source moves by that
	///        degree's offset; one moved out of the octave is dropped. @p notes outside @ref source are dropped too.
	[[nodiscard]] PitchClassSet apply_to(PitchClassSet notes) const;

	/// @brief Whether no degree moves. With source != target this keeps every note's pitch and changes only the scale
	///        around them. A letter mapping always may move notes.
	[[nodiscard]] bool is_identity() const;
};

} // namespace deluge::music
