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
#include "model/edits/pad_notes.h"
#include "model/edits/reversible_edit.h"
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
	/// @brief The note at @p pos on @p row set @p new_length long, as an Edit in the NOTE_EDIT step.
	/// @return Whether its length changed.
	static bool set_length(project::NoteRowAddress row, int32_t pos, int32_t old_length, int32_t new_length) {
		edits::SetNoteLength edit{row, pos, new_length};
		edits::Context ctx{*currentSong, currentSong->project};
		return edits::apply(ctx, edit,
		                    edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED})
		           == Error::NONE
		       && edit.length_set() != old_length;
	}

public:
	std::optional<bind::PlacedNote> place(project::RowAddress row, uint32_t pos, uint32_t length,
	                                      std::optional<uint8_t> velocity) override {
		if (length == 0 || currentSong == nullptr) {
			return std::nullopt;
		}
		auto* clip = static_cast<::InstrumentClip*>(currentSong->getCurrentClip());
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT
		    || std::visit([](const auto& r) { return r.clip; }, row) != project::ClipId{clip->id()}) {
			return std::nullopt;
		}
		// A new row is as long as the clip: a place beyond that is refused before any row is made
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = instrumentClipView.note_edit_row(memory, row, /*create=*/false);
		const int32_t row_length =
		    stack != nullptr && stack->getNoteRowAllowNull() != nullptr ? stack->getLoopLength() : clip->loopLength();
		if (pos >= static_cast<uint32_t>(row_length)) {
			return std::nullopt;
		}
		// A given velocity becomes the instrument's default, as the note editor's add sets it; a refused place puts the
		// old default back
		auto* instrument = static_cast<Instrument*>(clip->output);
		const uint8_t old_default = instrument->defaultVelocity;
		if (velocity.has_value()) {
			instrument->setDefaultVelocity(*velocity);
		}
		const auto width = static_cast<int32_t>(std::min<uint32_t>(length, clip->getWrapEditLevel()));
		edits::PlaceNote edit{row, static_cast<int32_t>(pos), width, width};
		edits::Context ctx{*currentSong, currentSong->project};
		const Error error = edits::apply(
		    ctx, edit, edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED});
		if (error == Error::INSUFFICIENT_RAM) {
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		std::optional<bind::PlacedNote> out;
		if (error == Error::NONE && edit.placed()) {
			const edits::PlacedNoteValues& note = *edit.placed();
			out = bind::PlacedNote{
			    .note = {.row = note.row, .pos = static_cast<uint32_t>(note.pos), .length = 0},
			    .velocity = note.velocity,
			    .probability = note.probability,
			    .iterance = note.iterance,
			    .fill = static_cast<project::FillMode>(note.fill),
			};
			if (edit.made_row()) {
				instrumentClipView.follow_made_row(std::get<project::PitchRow>(row), *clip->find_row(note.row.row));
			}
		}
		else {
			instrument->setDefaultVelocity(old_default);
		}
		end_step(ActionType::NOTE_EDIT);
		return out;
	}

	bool remove(project::NoteSpan notes) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		if (row_with_note(memory, notes) == nullptr) {
			return false;
		}
		edits::RemoveNotes edit{notes};
		edits::Context ctx{*currentSong, currentSong->project};
		const bool removed =
		    edits::apply(ctx, edit,
		                 edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED})
		    == Error::NONE;
		end_step(ActionType::NOTE_EDIT);
		return removed;
	}

	bool set_tail(project::NoteSpan note, uint32_t end) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = row_with_note(memory, note);
		if (stack == nullptr) {
			return false;
		}
		Note& tailed = *last_note(*stack->getNoteRow(), note);
		int32_t new_length = static_cast<int32_t>(end) - tailed.pos;
		if (new_length < 0) {
			new_length += stack->getLoopLength(); // a wrapped note
		}
		if (new_length == 0) {
			return false;
		}
		const bool changed = set_length(note.row, tailed.pos, tailed.getLength(), new_length);
		end_step(ActionType::NOTE_EDIT);
		return changed;
	}

	bool change_lengths(std::span<const project::NoteSpan> notes, int32_t squares) override {
		bool changed = false;
		for (const project::NoteSpan& span : notes) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* stack = row_with_note(memory, span);
			if (stack == nullptr) {
				continue;
			}
			Note& lengthened = *last_note(*stack->getNoteRow(), span);
			const int32_t old_length = lengthened.getLength();
			const int32_t new_length =
			    old_length
			    + squares * static_cast<int32_t>(instrumentClipView.getSquareWidth(0, stack->getLoopLength()));
			if (new_length <= 0 || new_length == old_length) {
				continue;
			}
			changed |= set_length(span.row, lengthened.pos, old_length, new_length);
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
			carry_presses(span, offset, nudged);
		}
		end_step(ActionType::NOTE_NUDGE);
		return moved;
	}

	std::optional<bind::MovedNotes> move_by_semitone(std::span<const project::NoteSpan> notes, int8_t offset) override {
		const ::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output->type == OutputType::KIT
		    || !held_slots(notes).has_value()) {
			return std::nullopt;
		}
		return moved_by(*held_slots(notes), [&] { instrumentClipView.nudgeHeldNotesBySemitone(offset); });
	}

	std::optional<bind::MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                            int32_t rows) override {
		const ::Clip* current = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (current == nullptr || current->type != ClipType::INSTRUMENT || current->id() != clip.clip_id
		    || !held_slots(notes).has_value()) {
			return std::nullopt;
		}
		return moved_by(*held_slots(notes), [&] {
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

	/// @brief The press slots holding @p notes, one each and in the order given; none unless @p notes are every held
	///        press's note, each once.
	[[nodiscard]] static std::optional<base::FixedVector<uint8_t, bind::kMaxMovedNotes>>
	held_slots(std::span<const project::NoteSpan> notes) {
		if (notes.empty() || notes.size() != note_edit::count()) {
			return std::nullopt;
		}
		base::FixedVector<uint8_t, bind::kMaxMovedNotes> slots;
		for (const project::NoteSpan& span : notes) {
			std::optional<uint8_t> found;
			for (uint8_t slot = 0; slot < note_edit::kSlots && !found.has_value(); slot++) {
				const std::optional<note_edit::Press> press = note_edit::at(slot);
				if (press.has_value() && note_edit::span_of(*press) == span
				    && std::ranges::find(slots, slot) == slots.end()) {
					found = slot;
				}
			}
			if (!found.has_value() || !slots.push_back(*found)) {
				return std::nullopt;
			}
		}
		return slots;
	}

	/// @brief The notes the presses in @p slots hold, in that order.
	[[nodiscard]] static bind::MovedNotes notes_in(const base::FixedVector<uint8_t, bind::kMaxMovedNotes>& slots) {
		bind::MovedNotes notes;
		for (const uint8_t slot : slots) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
				(void)notes.push_back(note_edit::span_of(*press));
			}
		}
		return notes;
	}

	/// @brief Run @p move on the held presses. @return Where the presses in @p slots are after it, in that order; none
	///        when nothing moved.
	// TODO(c++26): take std::function_ref<void()> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1
	// does not).
	template <typename Move>
	[[nodiscard]] static std::optional<bind::MovedNotes>
	moved_by(const base::FixedVector<uint8_t, bind::kMaxMovedNotes>& slots, Move&& move) {
		const bind::MovedNotes before = notes_in(slots);
		move();
		const bind::MovedNotes after = notes_in(slots);
		if (std::ranges::equal(before, after)) {
			return std::nullopt;
		}
		return after;
	}

	/// @brief The held presses on @p span carried with its note, as the held-note turn carries them: turned (no delete
	///        on release), a square from now on so a scroll leaves it, and at the note's new place when it moved.
	static void carry_presses(const project::NoteSpan& span, int32_t offset,
	                          const InstrumentClipView::NoteNudge& nudged) {
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value() || note_edit::span_of(*press) != span) {
				continue;
			}
			press->delete_on_release = false;
			if (offset != 0) {
				press->blurred = true;
			}
			if (nudged.moved) {
				press->pos = static_cast<uint32_t>(nudged.pos);
				press->first_note.reset(); // the press is on the moved note now
			}
			note_edit::update(slot, *press);
		}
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
