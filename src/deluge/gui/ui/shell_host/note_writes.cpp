/// @file
/// @brief The host's NoteWrites: the instrument clip view's own placement, tail, removal and nudge members, the ones
///        its pad and encoder arms call, on the notes a span names; the semitone move and the scroll ride on the held
///        presses, as the view's own moves run.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/note_params.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::gui::shell_host {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief The host's NoteWrites; a friend of the instrument clip view, whose placement members it runs.
class HostNoteWrites final : public bind::NoteWrites {
public:
	std::optional<bind::PlacedNote> place(project::RowTarget row, uint32_t pos, uint32_t length,
	                                      std::optional<uint8_t> velocity) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = instrumentClipView.note_edit_row(memory, row, /*create=*/true);
		if (stack == nullptr || stack->getNoteRowAllowNull() == nullptr || length == 0
		    || pos >= static_cast<uint32_t>(stack->getLoopLength())) {
			return std::nullopt;
		}
		auto* clip = static_cast<::InstrumentClip*>(stack->getTimelineCounter());
		// A velocity becomes the instrument's default, which a new note takes, as the note editor's add sets it.
		if (velocity.has_value()) {
			static_cast<Instrument*>(clip->output)->setDefaultVelocity(*velocity);
		}
		Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		const auto width = static_cast<int32_t>(std::min<uint32_t>(length, clip->getWrapEditLevel()));
		const InstrumentClipView::SquarePlacement placed = instrumentClipView.place_square(
		    stack, static_cast<int32_t>(pos), width, width, action, /*extendPrevious=*/false);
		if (placed.type == 0) {
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		std::optional<bind::PlacedNote> out;
		if (placed.type == SQUARE_NEW_NOTE && placed.last != nullptr) {
			Note& note = *placed.last;
			const std::optional<project::NoteRowAddress> address =
			    deluge::bridge::address_of(*clip, *stack->getNoteRow());
			out = bind::PlacedNote{
			    .note = {.row = address.value_or(project::NoteRowAddress{}),
			             .pos = static_cast<uint32_t>(note.pos),
			             .length = 0},
			    .velocity = static_cast<uint8_t>(note.getVelocity()),
			    .probability = static_cast<uint8_t>(note.getProbability()),
			    .iterance = note.getIterance(),
			    .fill = static_cast<project::FillMode>(note.getFill()),
			};
		}
		end_step(ActionType::NOTE_EDIT);
		return out;
	}

	bool remove(project::NoteSpan notes) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = row_with_note(memory, notes);
		if (stack == nullptr) {
			return false;
		}
		// a single note's square is the note's own start
		instrumentClipView.clear_square(stack, static_cast<int32_t>(notes.pos),
		                                notes.length > 0 ? static_cast<int32_t>(notes.length) : 1);
		end_step(ActionType::NOTE_EDIT);
		return true;
	}

	bool set_tail(project::NoteSpan note, uint32_t end) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = row_with_note(memory, note);
		if (stack == nullptr) {
			return false;
		}
		Note& tailed = *last_note(*stack->getNoteRow(), note);
		int32_t newLength = static_cast<int32_t>(end) - tailed.pos;
		if (newLength < 0) {
			newLength += stack->getLoopLength(); // a wrapped note
		}
		if (newLength == 0) {
			return false;
		}
		Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		const int32_t oldLength = tailed.getLength();
		const bool changed =
		    instrumentClipView.set_note_length(stack, tailed.pos, oldLength, newLength, action) != oldLength;
		end_step(ActionType::NOTE_EDIT);
		return changed;
	}

	bool change_lengths(std::span<const project::NoteSpan> notes, int32_t squares) override {
		bool changed = false;
		Action* action = nullptr;
		for (const project::NoteSpan& span : notes) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* stack = row_with_note(memory, span);
			if (stack == nullptr) {
				continue;
			}
			Note& lengthened = *last_note(*stack->getNoteRow(), span);
			const int32_t oldLength = lengthened.getLength();
			const int32_t newLength =
			    oldLength
			    + squares * static_cast<int32_t>(instrumentClipView.getSquareWidth(0, stack->getLoopLength()));
			if (newLength <= 0 || newLength == oldLength) {
				continue;
			}
			if (action == nullptr) {
				action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
			}
			changed |=
			    instrumentClipView.set_note_length(stack, lengthened.pos, oldLength, newLength, action) != oldLength;
		}
		end_step(ActionType::NOTE_EDIT);
		return changed;
	}

	bool nudge(std::span<const project::NoteSpan> notes, int32_t offset) override {
		// the nudge drags its automation a tick at a time, as the held-note turn does
		offset = std::clamp<int32_t>(offset, -1, 1);
		bool moved = false;
		for (const project::NoteSpan& span : notes) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* stack = row_with_note(memory, span);
			if (stack == nullptr) {
				continue;
			}
			const InstrumentClipView::NoteNudge nudged =
			    instrumentClipView.nudge_note(stack, static_cast<int32_t>(span.pos), offset);
			if (nudged.error != Error::NONE) {
				display->displayError(nudged.error);
				break;
			}
			moved |= nudged.moved;
		}
		end_step(ActionType::NOTE_NUDGE);
		return moved;
	}

	std::optional<bind::MovedNotes> move_by_semitone(std::span<const project::NoteSpan> notes, int8_t offset) override {
		const ::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output->type == OutputType::KIT
		    || !held_are(notes)) {
			return std::nullopt;
		}
		return moved_by([&] { instrumentClipView.nudgeHeldNotesBySemitone(offset); });
	}

	std::optional<bind::MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                            int32_t rows) override {
		const ::Clip* current = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (current == nullptr || current->type != ClipType::INSTRUMENT || current->id() != clip.clip_id
		    || !held_are(notes)) {
			return std::nullopt;
		}
		return moved_by([&] {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			(void)instrumentClipView.scrollVertical(rows, /*draggingNoteRow=*/false,
			                                        currentSong->setupModelStackWithCurrentClip(memory));
		});
	}

private:
	/// @brief The row @p span is on, its stack built in @p memory, when a note starts in the span; null otherwise.
	[[nodiscard]] static ModelStackWithNoteRow* row_with_note(void* memory, const project::NoteSpan& span) {
		if (currentSong == nullptr) {
			return nullptr;
		}
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_at(memory, *currentSong, span.row);
		::NoteRow* row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
		if (row == nullptr) {
			return nullptr;
		}
		const Note* first = row->notes.tryGet(row->notes.firstAtOrAfter(static_cast<int32_t>(span.pos)));
		return first != nullptr && note_edit::in_span(first->pos, span) ? stack : nullptr;
	}

	/// @brief The note a span's tail edit acts on: its note, or a square's last, as a second press picks it.
	/// @pre A note starts in @p span (`row_with_note`).
	[[nodiscard]] static Note* last_note(::NoteRow& row, const project::NoteSpan& span) {
		if (span.length == 0) {
			return row.notes.tryGet(row.notes.firstAtOrAfter(static_cast<int32_t>(span.pos)));
		}
		return row.notes.tryGet(row.notes.firstAtOrAfter(static_cast<int32_t>(span.pos + span.length)) - 1);
	}

	/// @brief The held presses' notes, in slot order.
	[[nodiscard]] static bind::MovedNotes held_notes() {
		bind::MovedNotes held;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
				(void)held.push_back(note_edit::span_of(*press));
			}
		}
		return held;
	}

	/// @brief Whether @p notes are the held presses' notes, in slot order: the moves carry the presses with them.
	[[nodiscard]] static bool held_are(std::span<const project::NoteSpan> notes) {
		const bind::MovedNotes held = held_notes();
		return !notes.empty() && std::ranges::equal(held, notes);
	}

	/// @brief Run @p move on the held presses. @return Where they are after it; none when nothing moved.
	// TODO(c++26): take std::function_ref<void()> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1
	// does not).
	template <typename Move>
	[[nodiscard]] static std::optional<bind::MovedNotes> moved_by(Move&& move) {
		const bind::MovedNotes before = held_notes();
		move();
		const bind::MovedNotes after = held_notes();
		if (std::ranges::equal(before, after)) {
			return std::nullopt;
		}
		return after;
	}

	/// @brief End the write's undo step: an empty step is dropped, and with no edit pad held the step closes, so the
	///        next write is a step of its own; a held pad keeps it open for the hold's next edit, as legacy's release
	///        closes it.
	static void end_step(ActionType type) {
		actionLogger.drop_newest_step_if_empty();
		if (note_edit::count() == 0) {
			actionLogger.closeAction(type);
		}
	}
};

bind::NoteWrites& note_writes() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteWrites host;
	return host;
}

} // namespace deluge::gui::shell_host
