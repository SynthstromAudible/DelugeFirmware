#pragma once

/// @file
/// @brief The note readout: the one popup the note-editing scenes show a held note's, a row's or a drum's value in,
///        and whether it is still up. The "show, then edit" gestures read it: a turn's first detent shows the value,
///        and a detent while its readout is up changes it.

#include "base/notify/notice_queue.h"
#include "project/iterance.h"
#include "project/note_params.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief What the readout shows: a value a turn of the same family changes while it is up, or anything else.
enum class ReadoutKind : uint8_t { General, Probability, Iterance, Fill };

/// @brief Legacy's `PopupType` value for @p kind, numbered as `ui/shell/notices.cppm` mirrors it: GENERAL 1,
///        PROBABILITY 3, ITERANCE 4, FILL 5.
[[nodiscard]] constexpr uint8_t popup_type_of(ReadoutKind kind) {
	switch (kind) {
	case ReadoutKind::Probability:
		return 3;
	case ReadoutKind::Iterance:
		return 4;
	case ReadoutKind::Fill:
		return 5;
	case ReadoutKind::General:
		break;
	}
	return 1;
}

/// @brief The note readout. One per shell, inside its `NoteEditSession`; all zeros is its first state, so the
///        session stays constant-initialised. A readout stays until something takes the popup slot.
class NoteReadout {
public:
	/// @brief Show @p text as a readout of @p kind.
	void show(std::string_view text, ReadoutKind kind);
	/// @brief Show the l10n string @p string_id as a readout of @p kind, resolved where it is shown.
	void show(uint16_t string_id, ReadoutKind kind);
	/// @brief A popup raised elsewhere (a held drum's name, an audition's note) is the readout now, a general one.
	///        A @p token of 0 (a popup a chord layout did not raise) leaves the last readout standing.
	void own(base::notify::PopupToken token);

	/// @return Whether the readout is still up: nothing else took the popup slot since it was raised.
	[[nodiscard]] bool up() const;
	/// @return The readout's kind while it is up, else none.
	[[nodiscard]] std::optional<ReadoutKind> kind() const;
	/// @return Whether a readout of @p kind is up.
	[[nodiscard]] bool showing(ReadoutKind kind) const { return this->kind() == kind; }
	/// @return Whether a probability, iterance or fill readout is up: a note or row param turn while one is changes
	///         the value it shows.
	[[nodiscard]] bool param_showing() const;

	/// @return The note param a select turn of @p offset over held notes edits: the one whose readout is up, else
	///         probability for a turn down and iterance for a turn up; none for no turn with neither up.
	[[nodiscard]] std::optional<project::NoteParam> probability_or_iterance(int32_t offset) const;
	/// @return `probability_or_iterance` for an auditioned row.
	[[nodiscard]] std::optional<project::RowParam> row_probability_or_iterance(int32_t offset) const;

	/// @name The value readouts, worded as the clip views show them
	/// @{
	/// @param probability The value in twentieths, a latched one's latch bit above its low seven bits.
	void show_probability(int32_t probability, bool latched);
	void show_iterance(project::Iterance iterance);
	/// @param fill A `project::FillMode` value.
	void show_fill(int32_t fill);
	/// @}

private:
	base::notify::PopupToken token_ = 0;
	ReadoutKind kind_ = ReadoutKind::General;
};

} // namespace deluge::ui::scenes::services
