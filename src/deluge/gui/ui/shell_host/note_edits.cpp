/// @file
/// @brief The host's NoteEdits: reads by address from the song's rows and notes, writes through the instrument clip
///        view's note-param and row-param engines, which every other caller of those edits runs too.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/note_params.h"
#include "model/edits/setting_edit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief The row @p span is on and the index of its first note there; none with no song, no row or no note.
struct SpanNotes {
	::NoteRow* row;
	int32_t first;
};
[[nodiscard]] std::optional<SpanNotes> notes_of(const project::NoteSpan& span) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	::NoteRow* row = deluge::bridge::row_at(*currentSong, span.row);
	if (row == nullptr) {
		return std::nullopt;
	}
	const int32_t first = row->notes.firstAtOrAfter(static_cast<int32_t>(span.pos));
	const Note* note = row->notes.tryGet(first);
	if (note == nullptr || !note_edit::in_span(note->pos, span)) {
		return std::nullopt;
	}
	return SpanNotes{.row = row, .first = first};
}

/// @brief The first note @p span reaches; null with none.
[[nodiscard]] Note* first_note(const project::NoteSpan& span) {
	const std::optional<SpanNotes> notes = notes_of(span);
	return notes.has_value() ? notes->row->notes.tryGet(notes->first) : nullptr;
}

/// @brief The row @p row names, when it has one: a `PitchRow` has none.
[[nodiscard]] const ::NoteRow* existing_row(const project::RowAddress& row) {
	const auto* address = std::get_if<project::NoteRowAddress>(&row);
	if (address == nullptr || currentSong == nullptr) {
		return nullptr;
	}
	return deluge::bridge::row_at(*currentSong, *address);
}

/// @brief The velocity a held press on @p span shows: its square's mean as the clip view last read it, else the
///        press's own; none when no press holds the span.
[[nodiscard]] std::optional<uint8_t> held_velocity(const project::NoteSpan& span) {
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		const std::optional<note_edit::Press> press = note_edit::at(slot);
		if (!press.has_value() || note_edit::span_of(*press) != span) {
			continue;
		}
		const SquareInfo& square = instrumentClipView.press_square(slot);
		return square.isValid ? static_cast<uint8_t>(square.averageVelocity) : press->velocity;
	}
	return std::nullopt;
}

class HostNoteEdits final : public bind::NoteEdits {
public:
	[[nodiscard]] std::optional<uint8_t> velocity(project::NoteSpan notes) const override {
		// a held press shows the square the clip view read for it, which an edit through the press keeps current
		if (const std::optional<uint8_t> held = held_velocity(notes)) {
			return held;
		}
		const std::optional<SpanNotes> found = notes_of(notes);
		if (!found.has_value()) {
			return std::nullopt;
		}
		uint32_t sum = 0;
		uint32_t count = 0;
		int32_t index = found->first;
		for (Note* note = found->row->notes.tryGet(index); note != nullptr && note_edit::in_span(note->pos, notes);
		     note = found->row->notes.tryGet(++index)) {
			sum += note->getVelocity();
			++count;
		}
		return note_edit::mean_velocity(sum, count);
	}

	[[nodiscard]] std::optional<uint8_t> probability(project::NoteSpan notes) const override {
		Note* note = first_note(notes);
		return note != nullptr ? std::optional{static_cast<uint8_t>(note->getProbability())} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::Iterance> iterance(project::NoteSpan notes) const override {
		Note* note = first_note(notes);
		return note != nullptr ? std::optional{note->getIterance()} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::FillMode> fill(project::NoteSpan notes) const override {
		Note* note = first_note(notes);
		return note != nullptr ? std::optional{static_cast<project::FillMode>(note->getFill())} : std::nullopt;
	}

	void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) override {
		instrumentClipView.change_notes(notes, change);
	}

	[[nodiscard]] std::optional<uint8_t> row_probability(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{found->probabilityValue} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::Iterance> row_iterance(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{found->iteranceValue} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::FillMode> row_fill(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{static_cast<project::FillMode>(found->fillValue)} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::SequenceDirection> row_direction(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{found->sequenceDirectionMode()} : std::nullopt;
	}

	void change_row(project::RowAddress row, project::RowParamChange change) override {
		// the row editor's fill: a row's fill changes which of its notes fill mode plays, which the grid shows
		if (instrumentClipView.change_row(row, change) && change.param == project::RowParam::FILL
		    && currentSong->isFillModeActive()) {
			uiNeedsRendering(&instrumentClipView);
		}
	}

	void set_row_direction(project::RowAddress row, project::SequenceDirection direction) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = instrumentClipView.note_edit_row(memory, row, /*create=*/true);
		::NoteRow* found = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
		if (found == nullptr) {
			return;
		}
		deluge::edits::noteRowSettingFor(
		    *found, *static_cast<::InstrumentClip*>(stack->getTimelineCounter()), "sequenceDirection",
		    deluge::serialization::Value::makeScalar(std::string{deluge::project::to_string(direction)}));
	}
};

} // namespace

bind::NoteEdits& note_edits() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteEdits host;
	return host;
}

void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) {
	note_edits().change_notes(notes, change);
}

void change_row(project::RowAddress row, project::RowParamChange change) {
	(void)instrumentClipView.change_row(row, change);
}

std::optional<project::NoteParam> probability_or_iterance_turn(int32_t offset) {
	const bool probability_up = display->hasPopupOfType(PopupType::PROBABILITY);
	const bool iterance_up = display->hasPopupOfType(PopupType::ITERANCE);
	if (probability_up || (!iterance_up && offset < 0)) {
		return project::NoteParam::PROBABILITY;
	}
	if (iterance_up || offset > 0) {
		return project::NoteParam::ITERANCE;
	}
	return std::nullopt;
}

std::optional<project::RowParam> probability_or_iterance_row_turn(int32_t offset) {
	const std::optional<project::NoteParam> param = probability_or_iterance_turn(offset);
	if (!param.has_value()) {
		return std::nullopt;
	}
	return *param == project::NoteParam::PROBABILITY ? project::RowParam::PROBABILITY : project::RowParam::ITERANCE;
}

} // namespace deluge::gui::shell_host
