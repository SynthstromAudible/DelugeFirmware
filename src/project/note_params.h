#pragma once

#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <optional>
#include <variant>

namespace deluge::project {

/// @brief The notes one held pad reaches: the note starting at `pos`, or, for a square zoomed out past one note
///        (`length` > 0), every note starting in [pos, pos + length).
struct NoteSpan {
	NoteRowAddress row{};
	uint32_t pos = 0;    ///< ticks from the clip's start
	uint32_t length = 0; ///< ticks; 0 for one note
	auto operator<=>(const NoteSpan&) const = default;
};

/// @brief A melodic clip's pitch that has no row yet: what a row write creates its row at.
struct PitchRow {
	ClipId clip{};
	int16_t pitch = 0; ///< the MIDI note the row would play
	auto operator<=>(const PitchRow&) const = default;
};

/// @brief The row a row read or write reaches: the row itself, or a melodic pitch with none yet. A read of a
///        `PitchRow` answers nothing; only a write creates the row, in the same undo step as the change. A write
///        resolves the row, once it exists, to the row bridge's `RowTarget`, as a `ParamAddress` resolves to a
///        `LaneTarget`.
using RowAddress = std::variant<NoteRowAddress, PitchRow>;

/// @brief A note's own params, as the note editor and the held-note encoders change them.
enum class NoteParam : uint8_t { VELOCITY, PROBABILITY, ITERANCE, FILL };

/// @brief A row's params, as the note-row editor changes them.
enum class RowParam : uint8_t { PROBABILITY, ITERANCE, FILL };

/// @brief One change to a note param: by detents, or (iterance only) to a value outright.
struct NoteParamChange {
	NoteParam param = NoteParam::VELOCITY;
	int32_t offset = 0;                 ///< signed detents; ignored when `iterance` is set
	std::optional<Iterance> iterance{}; ///< set: the custom iterance written outright
	bool through_custom = true;         ///< an iterance detent may step between the presets and the custom setting
	bool wraps = true; ///< a fill detent past the last mode wraps round to the first (the menu editors stop)
	bool operator==(const NoteParamChange&) const = default;
};

/// @brief One change to a row param: by detents, or (iterance only) to a value outright.
struct RowParamChange {
	RowParam param = RowParam::PROBABILITY;
	int32_t offset = 0;
	std::optional<Iterance> iterance{};
	bool through_custom = true;
	bool wraps = true; ///< a fill detent past the last mode wraps round to the first (the menu editors stop)
	bool operator==(const RowParamChange&) const = default;
};

} // namespace deluge::project
