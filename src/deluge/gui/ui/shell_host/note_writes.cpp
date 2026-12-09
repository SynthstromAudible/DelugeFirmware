/// @file
/// @brief The host's NoteWrites and the clip grid's edit pads on the same bodies: a press's square (placed, extended
///        or read), a tail press, a release's removal and the held notes' nudge, on the rows the presses name; the
///        held notes' semitone move and their ride on the clip view's scroll, each one `MoveNotes` that carries the
///        presses to where their notes went.

#include "gui/ui/shell_host/shell_host.h"

#include "base/fixed_vector.h"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/add_note.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clip_length.h"
#include "model/edits/move_notes.h"
#include "model/edits/nudge_note.h"
#include "model/edits/pad_notes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_note_row_length.h"
#include "model/edits/square.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "music/accidental_display.h"
#include "project/clip_address.h"
#include "project/note_params.h"
#include "storage/flash_storage.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::gui::shell_host {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief The host's NoteWrites; a friend of the instrument clip view, whose press bookkeeping it runs.
class HostNoteWrites final : public bind::NoteWrites {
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
		const std::optional<deluge::bridge::RowTarget> existing = row_for_edit(row, /*create=*/false);
		const int32_t row_length = existing.has_value() && existing->row->loopLengthIfIndependent() != 0
		                               ? existing->row->loopLengthIfIndependent()
		                               : clip->loopLength();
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
		const Error error = edits::apply(ctx, edit, kNoteEditStep);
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
				follow_made_row(std::get<project::PitchRow>(row), note.row.row);
			}
		}
		else {
			instrument->setDefaultVelocity(old_default);
		}
		end_step(ActionType::NOTE_EDIT);
		return out;
	}

	bool remove(project::NoteSpan notes) override {
		// The square is cleared whether or not a note starts in it, as a release clears its square
		if (currentSong == nullptr || !deluge::bridge::row_target(*currentSong, notes.row).has_value()) {
			return false;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		const bool had_note = row_with_note(memory, notes) != nullptr;
		edits::RemoveNotes edit{notes};
		edits::Context ctx{*currentSong, currentSong->project};
		const bool removed = edits::apply(ctx, edit, kNoteEditStep) == Error::NONE;
		end_step(ActionType::NOTE_EDIT);
		return had_note && removed;
	}

	bool set_tail(project::NoteSpan note, uint32_t end) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = row_with_note(memory, note);
		if (stack == nullptr) {
			return false;
		}
		Note& tailed = *last_note(*stack->getNoteRow(), note);
		const int32_t pos = tailed.pos;
		const int32_t old_length = tailed.getLength();
		int32_t new_length = static_cast<int32_t>(end) - pos;
		if (new_length < 0) {
			new_length += stack->getLoopLength(); // a wrapped note
		}
		if (new_length == 0) {
			return false;
		}
		const bool changed = take_tail(note.row, *stack, pos, old_length, new_length) != old_length;
		close_step_unless_held(ActionType::NOTE_EDIT);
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
			const int32_t pos = lengthened.pos;
			const int32_t old_length = lengthened.getLength();
			const int32_t new_length = old_length + squares * square_width(0, stack->getLoopLength());
			if (new_length <= 0 || new_length == old_length) {
				continue;
			}
			changed |= set_length(span.row, pos, new_length).value_or(old_length) != old_length;
		}
		end_step(ActionType::NOTE_EDIT);
		return changed;
	}

	bool nudge(std::span<const project::NoteSpan> notes, int32_t offset) override {
		const Nudged nudged = nudge_spans(notes, offset);
		if (nudged.error != Error::NONE) {
			display->displayError(nudged.error);
		}
		end_step(ActionType::NOTE_NUDGE);
		return nudged.moved;
	}

	std::optional<bind::MovedNotes> move_by_semitone(std::span<const project::NoteSpan> notes, int8_t offset) override {
		::InstrumentClip* clip = current_melodic_clip();
		const std::optional<base::FixedVector<uint8_t, bind::kMaxMovedNotes>> slots = held_slots(notes);
		if (clip == nullptr || !slots.has_value()) {
			return std::nullopt;
		}
		return moved_by(*slots, [&] { move_held_by_semitone(*clip, offset); });
	}

	std::optional<bind::MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                            int32_t rows) override {
		const ::Clip* current = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (current == nullptr || current->type != ClipType::INSTRUMENT || current->id() != clip.clip_id
		    || !held_slots(notes).has_value()) {
			return std::nullopt;
		}
		return moved_by(*held_slots(notes), [&] { scroll_note_rows(clip, rows); });
	}

	/// @brief Drop the MPE kept for the press in @p slot, whose press begins or ends.
	static void forget_expression(uint8_t slot) {
		if (slot < note_edit::kSlots) {
			left_behind()[slot] = {};
		}
	}

	/// @brief The ride's start, before the view scrolls: a press on a blurred square, or whose row is gone, is let go
	///        (a square of several notes cannot ride); the rest forget an accidental they were on, as each lands on the
	///        in-scale row under its pad; the NOTE_EDIT step opens or is joined, keeping the scroll before.
	static void begin_ride() {
		(void)actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value()) {
				continue;
			}
			if (press->blurred) {
				let_go(slot, press->y, /*reassess=*/true);
				continue;
			}
			if (press->delete_on_scroll && !deluge::bridge::row_target(*currentSong, press->row).has_value()) {
				let_go(slot, press->y, /*reassess=*/true); // no note left to carry along
				continue;
			}
			press->accidental_pitch.reset();
			note_edit::update(slot, *press);
		}
	}

	/// @brief The ride's end, after the view scrolled: each press's note moved to the row now under its pad (a
	///        pitch's made; a kit's pad over no row takes the note off and lets the press go), the step keeping the
	///        scroll after. A press whose note found its new row taken stays held with no note, and lands it on a later
	///        scroll's free row.
	static void end_ride(::InstrumentClip& clip) {
		Action* step = open_step(clip);
		const bool kit = clip.output->type == OutputType::KIT;
		std::array<std::optional<project::RowAddress>, note_edit::kSlots> to{};
		std::vector<deluge::edits::NoteMove> moves;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value()) {
				continue;
			}
			to[slot] = row_under(clip, press->y);
			if (press->delete_on_scroll) {
				moves.push_back({.from = press->row,
				                 .pos = static_cast<int32_t>(press->pos),
				                 .to = to[slot],
				                 .length = static_cast<int32_t>(press->length),
				                 .expression = std::move(left_behind()[slot])});
			}
		}
		deluge::edits::MoveNotes edit{{.clip_id = clip.id()}, std::move(moves)};
		apply_moves(edit, step);
		size_t moved = 0;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value()) {
				continue;
			}
			const deluge::edits::MovedNote landed = press->delete_on_scroll
			                                            ? take_result(edit, moved++, *press, to[slot], slot, step)
			                                            : land_noteless(*press, to[slot], slot, step);
			carry(slot, landed, std::nullopt, /*no_row_is_error=*/!kit);
		}
		instrumentClipView.checkIfAllEditPadPressesEnded(false);
	}

private:
	friend std::optional<SquarePress> press_square(project::NoteRowAddress row, int32_t start, int32_t width,
	                                               int32_t length, bool extend_previous,
	                                               std::optional<int32_t> loop_length);
	friend std::optional<int32_t> press_tail(project::NoteRowAddress row, bool blurred, int32_t pos, int32_t length,
	                                         int32_t square_start, int32_t square_width);
	friend std::expected<bool, Error> nudge_held_notes(int32_t offset);

	/// @brief Whether a nudge moved a note, and the error that stopped it.
	struct Nudged {
		bool moved = false;
		Error error = Error::NONE;
	};

	/// @brief @p notes each nudged by @p offset ticks, clamped to ±1 (the automation a nudge drags moves a tick at a
	///        time), as the held-note horizontal turn nudges them: the presses on each marked turned and, for a move, a
	///        square from now on so a scroll leaves it, then carried to the note's new place. A note stops where
	///        another sits; an error stops the rest.
	static Nudged nudge_spans(std::span<const project::NoteSpan> notes, int32_t offset) {
		offset = std::clamp<int32_t>(offset, -1, 1);
		Nudged out;
		for (const project::NoteSpan& span : notes) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* stack =
			    currentSong != nullptr ? deluge::bridge::row_stack_at(memory, *currentSong, span.row) : nullptr;
			if (stack == nullptr || stack->getNoteRowAllowNull() == nullptr) {
				continue;
			}
			const base::FixedVector<uint8_t, note_edit::kSlots> slots = slots_on(span);
			turn_presses(slots, offset != 0);
			const NoteNudge nudged = nudge_note(*stack, span.row, static_cast<int32_t>(span.pos), offset);
			if (nudged.error != Error::NONE) {
				out.error = nudged.error;
				return out;
			}
			if (nudged.moved) {
				out.moved = true;
				move_presses(slots, nudged.pos);
			}
		}
		return out;
	}

	/// @brief The tail press's write, in the NOTE_EDIT step, opened or joined though nothing changes: lengthening, the
	///        note at @p pos on @p stack's row made @p new_length long, stopping at the row's next note; shortening,
	///        the press's ticks past @p new_length ([@p pos + @p new_length, @p pos + @p old_length)) cleared on every
	///        screen, a note reaching in cut there, whether or not the press's note is still at @p pos.
	/// @return The length the press holds after.
	static int32_t take_tail(project::NoteRowAddress row, ModelStackWithNoteRow& stack, int32_t pos, int32_t old_length,
	                         int32_t new_length) {
		(void)actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		::NoteRow& note_row = *stack.getNoteRow();
		if (new_length > old_length) {
			new_length = std::min(new_length, note_row.getDistanceToNextNote(pos, &stack)); // not into the next note
			Note* note = note_row.notes.tryGet(note_row.notes.firstAtOrAfter(pos));
			if (note == nullptr || note->pos != pos || note->getLength() == new_length) {
				return new_length;
			}
			return set_length(row, pos, new_length).value_or(old_length);
		}
		if (new_length < old_length) {
			edits::ClearRowArea edit{row, pos + new_length, old_length - new_length, /*every_screen=*/true};
			edits::Context ctx{*currentSong, currentSong->project};
			(void)edits::apply(ctx, edit, kNoteEditStep);
		}
		return new_length;
	}

	/// @brief The NOTE_EDIT step a press's write opens or joins.
	static constexpr edits::StepOpening kNoteEditStep{.type = ActionType::NOTE_EDIT,
	                                                  .addition = ActionAddition::ALLOWED};

	/// @return The current clip when it is a melodic instrument clip; else null.
	[[nodiscard]] static ::InstrumentClip* current_melodic_clip() {
		::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output->type == OutputType::KIT) {
			return nullptr;
		}
		return static_cast<::InstrumentClip*>(clip);
	}

	/// @brief The held notes moved a semitone (@p offset's sign) as one: refused, nothing changed, when a press is on
	///        a blurred square or holds no note, or a note would leave the MIDI range or land over a note already on
	///        its new row. A note leaving the scale goes on its accidental's row, the press staying on its pad behind
	///        the in-scale row there. The old pitches' auditions stop; the new ones sound, the last shown.
	static void move_held_by_semitone(::InstrumentClip& clip, int32_t offset) {
		offset = std::clamp<int32_t>(offset, -1, 1);
		if (offset == 0) {
			return;
		}
		base::FixedVector<music::HeldNote, note_edit::kSlots> held;
		base::FixedVector<uint8_t, note_edit::kSlots> slots;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value()) {
				continue;
			}
			if (press->blurred || !press->delete_on_scroll) {
				return;
			}
			const std::optional<deluge::bridge::RowTarget> row = deluge::bridge::row_target(*currentSong, press->row);
			if (!row.has_value() || row->clip != &clip) {
				return;
			}
			(void)held.push_back({.pitch = row->row->y(),
			                      .pos = static_cast<int32_t>(press->pos),
			                      .length = static_cast<int32_t>(press->length)});
			(void)slots.push_back(slot);
		}
		if (held.empty()) {
			return;
		}
		// A note on the destination row overlapping the moved note's start, the row's last note wrapping round
		const auto occupied = [&](int32_t pitch, int32_t pos, int32_t /*length*/) {
			::NoteRow* row = clip.getNoteRowForYNote(pitch);
			if (row == nullptr || row->notes.empty()) {
				return false;
			}
			const int32_t loop_length =
			    row->loopLengthIfIndependent() != 0 ? row->loopLengthIfIndependent() : clip.loopLength();
			const int32_t right = row->notes.firstAtOrAfter(pos + 1);
			const bool wrapping = right == 0;
			const Note& note = wrapping ? *row->notes.tryGetLast() : row->notes[right - 1];
			const int32_t left_end = note.pos + note.length - (wrapping ? loop_length : 0);
			return left_end > pos;
		};
		if (!music::can_move_semitone(std::span{held.begin(), held.end()}, static_cast<int8_t>(offset), occupied)) {
			return;
		}

		for (const uint8_t slot : slots) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot);
			    press.has_value() && note_edit::row_velocity(press->y).has_value()) {
				instrumentClipView.sendAuditionNote(false, press->y, 127, 0);
				note_edit::set_row_velocity(press->y, std::nullopt);
			}
		}
		Action* step = open_step(clip);
		std::vector<deluge::edits::NoteMove> moves;
		for (size_t i = 0; i < slots.size(); i++) {
			const note_edit::Press press = *note_edit::at(slots[i]);
			moves.push_back({.from = press.row,
			                 .pos = static_cast<int32_t>(press.pos),
			                 .to = destination(press, held[i].pitch + offset),
			                 .length = static_cast<int32_t>(press.length),
			                 .expression = std::move(left_behind()[slots[i]])});
		}
		deluge::edits::MoveNotes edit{{.clip_id = clip.id()}, std::move(moves)};
		apply_moves(edit, step);
		for (size_t i = 0; i < slots.size(); i++) {
			const note_edit::Press press = *note_edit::at(slots[i]);
			const int32_t pitch = held[i].pitch + offset;
			const bool under_pad = pitch == clip.getYNoteFromYDisplay(press.y, currentSong);
			carry(slots[i], take_result(edit, i, press, destination(press, pitch), slots[i], step),
			      under_pad ? std::nullopt : std::optional{static_cast<int16_t>(pitch)},
			      /*no_row_is_error=*/true);
		}
		instrumentClipView.checkIfAllEditPadPressesEnded(false);

		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
				instrumentClipView.reassessAuditionStatus(press->y);
			}
		}
		uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
		instrumentClipView.drawActualNoteCode(static_cast<int16_t>(held[slots.size() - 1].pitch + offset));
	}

	/// @brief The NOTE_EDIT step a held-note move records into, opened or joined, keeping @p clip's scroll as the move
	///        leaves it for a redo; none outside a root view.
	static Action* open_step(::InstrumentClip& clip) {
		Action* step = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		if (step != nullptr) {
			step->updateYScrollClipViewAfter(clip);
		}
		return step;
	}

	/// @return The row a semitone move takes @p press's note to: the melodic row at @p pitch.
	[[nodiscard]] static project::RowAddress destination(const note_edit::Press& press, int32_t pitch) {
		return project::PitchRow{.clip = press.row.clip, .pitch = static_cast<int16_t>(pitch)};
	}

	/// @brief @p edit applied into @p step (none: unrecorded) when it has moves, so a ride that carries no note adds
	///        nothing to the step.
	static void apply_moves(deluge::edits::MoveNotes& edit, Action* step) {
		if (edit.empty()) {
			return;
		}
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		(void)deluge::edits::apply(ctx, edit, step);
	}

	/// @brief Per press slot, the whole MPE of the note a ride or move found no place for, or whose new gap cut its
	///        MPE short: put down with the note on the press's next move. Dropped when the press ends.
	[[nodiscard]] static std::array<deluge::edits::StolenExpression, note_edit::kSlots>& left_behind() {
		static std::array<deluge::edits::StolenExpression, note_edit::kSlots> expressions;
		return expressions;
	}

	/// @brief The whole MPE @p edit's move @p i hands back kept in @p slot, the slot of @p press, whose note the move
	///        was; a note that was not on its row any more put down on @p to from the press's values instead, into
	///        @p step.
	/// @return Where the note went; nowhere when the edit did not run.
	[[nodiscard]] static deluge::edits::MovedNote take_result(deluge::edits::MoveNotes& edit, size_t i,
	                                                          const note_edit::Press& press,
	                                                          const std::optional<project::RowAddress>& to,
	                                                          uint8_t slot, Action* step) {
		if (edit.moved().empty()) {
			return {}; // one answer per move once it ran; none when it did not
		}
		left_behind()[slot] = edit.take_expression(i);
		const deluge::edits::MovedNote& result = edit.moved()[i];
		if (!result.row.has_value() && to.has_value()) {
			return land_noteless(press, to, slot, step); // its note went from under it: put back from the press
		}
		return result;
	}

	/// @return The row under pad row @p y of @p clip now: a kit's row (none past its rows), or a melodic clip's pitch.
	[[nodiscard]] static std::optional<project::RowAddress> row_under(::InstrumentClip& clip, uint8_t y) {
		if (clip.output->type == OutputType::KIT) {
			const ::NoteRow* row = clip.getNoteRowOnScreen(y, currentSong);
			return row != nullptr ? deluge::bridge::address_of(clip, *row) : std::nullopt;
		}
		return project::PitchRow{.clip = project::ClipId{clip.id()},
		                         .pitch = static_cast<int16_t>(clip.getYNoteFromYDisplay(y, currentSong))};
	}

	/// @brief The note of @p press, in @p slot, which holds none (its note found its row taken, or went from under it),
	///        put on @p to (a pitch's row made) from the values the press keeps, with the MPE the slot kept, into
	///        @p step.
	/// @return Where it went.
	static deluge::edits::MovedNote land_noteless(const note_edit::Press& press,
	                                              const std::optional<project::RowAddress>& to, uint8_t slot,
	                                              Action* step) {
		const std::optional<deluge::bridge::RowTarget> row = to ? row_for_edit(*to, /*create=*/true) : std::nullopt;
		if (!row.has_value()) {
			return {};
		}
		deluge::edits::AddNote edit{row->address,
		                            static_cast<int32_t>(press.pos),
		                            static_cast<int32_t>(press.length),
		                            press.velocity,
		                            press.probability,
		                            press.iterance,
		                            std::to_underlying(press.fill)};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		(void)deluge::edits::apply(ctx, edit, step);
		if (edit.added()) {
			deluge::edits::put_down_expression(*currentSong, row->address, static_cast<int32_t>(press.pos), step,
			                                   left_behind()[slot]);
		}
		return {.row = row->address, .landed = edit.added()};
	}

	/// @brief The press in @p slot carried to where its note went (@p landed), behind @p accidental's row when given,
	///        holding the note when it landed; let go when there was no row for it, which is an error (no room) when
	///        @p no_row_is_error.
	static void carry(uint8_t slot, const deluge::edits::MovedNote& landed, std::optional<int16_t> accidental,
	                  bool no_row_is_error) {
		std::optional<note_edit::Press> press = note_edit::at(slot);
		if (!press.has_value()) {
			return;
		}
		if (!landed.row.has_value()) {
			if (no_row_is_error) {
				display->displayError(Error::INSUFFICIENT_RAM);
			}
			let_go(slot, press->y, /*reassess=*/false);
			return;
		}
		press->row = *landed.row;
		press->accidental_pitch = accidental;
		press->delete_on_release = false;
		press->delete_on_scroll = landed.landed;
		note_edit::update(slot, *press);
	}

	/// @brief Let go of the press in @p slot on pad row @p y, its audition reassessed when @p reassess.
	static void let_go(uint8_t slot, uint8_t y, bool reassess) {
		(void)instrumentClipView.end_edit_pad_press(slot);
		if (reassess) {
			instrumentClipView.checkIfAllEditPadPressesEnded(false);
			instrumentClipView.reassessAuditionStatus(y);
		}
	}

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

	/// @brief The note at @p pos on @p row set @p length long, as an Edit in the NOTE_EDIT step.
	/// @return The length set (clamped to the next note); none when the edit did not apply.
	static std::optional<int32_t> set_length(project::NoteRowAddress row, int32_t pos, int32_t length) {
		edits::SetNoteLength edit{row, pos, length};
		edits::Context ctx{*currentSong, currentSong->project};
		if (edits::apply(ctx, edit, kNoteEditStep) != Error::NONE) {
			return std::nullopt;
		}
		return edit.length_set();
	}

	/// @return The slots of the held presses on @p span.
	[[nodiscard]] static base::FixedVector<uint8_t, note_edit::kSlots> slots_on(const project::NoteSpan& span) {
		base::FixedVector<uint8_t, note_edit::kSlots> slots;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot);
			    press.has_value() && note_edit::span_of(*press) == span) {
				(void)slots.push_back(slot);
			}
		}
		return slots;
	}

	/// @brief The presses in @p slots turned, so a release keeps their notes; a square from now on when @p blur, so a
	///        scroll leaves them.
	static void turn_presses(const base::FixedVector<uint8_t, note_edit::kSlots>& slots, bool blur) {
		for (const uint8_t slot : slots) {
			if (std::optional<note_edit::Press> press = note_edit::at(slot)) {
				press->delete_on_release = false;
				press->blurred = press->blurred || blur;
				note_edit::update(slot, *press);
			}
		}
	}

	/// @brief The presses in @p slots carried to their nudged note at @p pos.
	static void move_presses(const base::FixedVector<uint8_t, note_edit::kSlots>& slots, int32_t pos) {
		for (const uint8_t slot : slots) {
			if (std::optional<note_edit::Press> press = note_edit::at(slot)) {
				press->pos = static_cast<uint32_t>(pos);
				press->first_note.reset(); // the press is on the moved note now
				note_edit::update(slot, *press);
			}
		}
	}

	/// @brief Where a nudged note went: its new position, or its old one when it did not move.
	struct NoteNudge {
		int32_t pos = 0;
		bool moved = false;
		Error error = Error::NONE; ///< the nudge's own failure, which the caller shows
	};

	/// @brief The note at @p pos on @p stack's row (@p row) nudged by @p offset ticks, wrapping in the row, with its
	///        automation (as the flash setting asks) and MPE, in the NOTE_NUDGE step every held note joins; unless a
	///        note sits where it would land. An @p offset of 0 only answers where it is.
	static NoteNudge nudge_note(ModelStackWithNoteRow& stack, project::NoteRowAddress row, int32_t pos,
	                            int32_t offset) {
		::NoteRow& note_row = *stack.getNoteRow();
		const int32_t row_length = stack.getLoopLength();
		int32_t new_pos = pos + offset;
		if (new_pos < 0) {
			new_pos += row_length;
		}
		else if (new_pos >= row_length) {
			new_pos -= row_length;
		}
		if (offset == 0) {
			return {.pos = new_pos};
		}
		// A note already where this one would land stops it. Nudging left from the row's start looks past the last
		// note, so it never finds one.
		const Note* landing = nullptr;
		if (offset > 0) {
			landing = note_row.notes.tryGet(new_pos == 0 ? 0 : note_row.notes.firstAtOrAfter(new_pos));
		}
		else if (pos != 0) {
			landing = note_row.notes.tryGet(note_row.notes.firstAtOrAfter(pos) - 1);
		}
		if (landing != nullptr && landing->pos == new_pos) {
			return {.pos = pos};
		}
		edits::NudgeNote edit{row, pos, offset, /*nudgeAutomation=*/!FlashStorage::automationNudgeNote,
		                      /*nudgeMPE=*/true};
		edits::Context ctx{*currentSong, currentSong->project};
		const Error error = edits::apply(
		    ctx, edit, edits::StepOpening{.type = ActionType::NOTE_NUDGE, .addition = ActionAddition::ALLOWED});
		if (error != Error::NONE) {
			return {.pos = pos, .error = error};
		}
		return {.pos = new_pos, .moved = true};
	}

	/// @brief Close the @p type step when no edit pad is held, so the next write is a step of its own; a held pad
	///        keeps it open for the hold's next edit, as legacy's release closes it.
	static void close_step_unless_held(ActionType type) {
		if (note_edit::count() == 0) {
			actionLogger.closeAction(type);
		}
	}

	/// @brief End the write's undo step: an empty step is dropped, and with no edit pad held the step closes, so the
	///        next write is a step of its own; a held pad keeps it open for the hold's next edit, as legacy's release
	///        closes it.
	static void end_step(ActionType type) {
		actionLogger.drop_newest_step_if_empty();
		close_step_unless_held(type);
	}
};

bind::NoteWrites& note_writes() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteWrites host;
	return host;
}

std::optional<SquarePress> press_square(project::NoteRowAddress row, int32_t start, int32_t width, int32_t length,
                                        bool extend_previous, std::optional<int32_t> loop_length) {
	(void)actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	edits::Context ctx{*currentSong, currentSong->project};
	if (loop_length.has_value()) {
		// The row's or the clip's length, in the press's step: not a length turn, so no run resumes
		if (const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*currentSong, row)) {
			if (target->row->loopLengthIfIndependent() != 0) {
				edits::SetNoteRowLength edit{row, *loop_length};
				(void)edits::apply(ctx, edit, HostNoteWrites::kNoteEditStep);
			}
			else {
				edits::SetClipLength edit{project::ClipAddress{target->clip->id()},
				                          static_cast<uint32_t>(*loop_length)};
				(void)edits::apply(ctx, edit, HostNoteWrites::kNoteEditStep);
			}
		}
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_at(memory, *currentSong, row);
	if (stack == nullptr || stack->getNoteRowAllowNull() == nullptr) {
		return std::nullopt;
	}
	::NoteRow& note_row = *stack->getNoteRow();
	auto& clip = *static_cast<::InstrumentClip*>(stack->getTimelineCounter());
	const bool allow_tails = clip.allowNoteTails(stack);
	const edits::Square square = edits::classify_square(note_row, stack->getLoopLength(), start, width, allow_tails);
	switch (square.kind) {
	case edits::SquareKind::HEAD:
		return SquarePress::HEAD;
	case edits::SquareKind::BLURRED:
		return SquarePress::BLURRED;
	case edits::SquareKind::TAIL:
		return SquarePress::TAIL;
	default:
		break;
	}
	// X held on the empty square after a note, on a row with tails: that note fills the square
	if (square.kind == edits::SquareKind::EXTENDABLE && extend_previous && allow_tails) {
		Note* previous = note_row.notes.tryGet(note_row.notes.firstAtOrAfter(square.first));
		if (previous == nullptr) {
			return std::nullopt;
		}
		edits::SetNoteLength edit{row, square.first, previous->getLength() + start + width - square.note_end};
		return edits::apply(ctx, edit, HostNoteWrites::kNoteEditStep) == Error::NONE
		           ? std::optional{SquarePress::EXTENDED}
		           : std::nullopt;
	}
	edits::PlaceNote edit{row, start, length, width};
	return edits::apply(ctx, edit, HostNoteWrites::kNoteEditStep) == Error::NONE && edit.placed()
	           ? std::optional{SquarePress::PLACED}
	           : std::nullopt;
}

std::optional<int32_t> press_tail(project::NoteRowAddress row, bool blurred, int32_t pos, int32_t length,
                                  int32_t square_start, int32_t square_width) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack =
	    currentSong != nullptr ? deluge::bridge::row_stack_at(memory, *currentSong, row) : nullptr;
	if (stack == nullptr || stack->getNoteRowAllowNull() == nullptr) {
		return std::nullopt;
	}
	if (blurred) {
		// several notes under the held square: the last before the pressed square's end
		::NoteRow& note_row = *stack->getNoteRow();
		Note* note = note_row.notes.tryGet(note_row.notes.firstAtOrAfter(square_start + square_width) - 1);
		if (note == nullptr) {
			return std::nullopt;
		}
		pos = note->pos;
		length = note->getLength();
	}
	// Up to the pressed square's start; through it when the note did not reach it
	int32_t new_length = square_start - pos;
	if (new_length < 0) {
		new_length += stack->getLoopLength(); // a wrapped note
	}
	if (length <= new_length) {
		new_length += square_width;
	}
	if (new_length == 0) {
		new_length = square_width; // never a note of no length
	}
	return HostNoteWrites::take_tail(row, *stack, pos, length, new_length);
}

std::expected<bool, Error> nudge_held_notes(int32_t offset) {
	base::FixedVector<project::NoteSpan, note_edit::kSlots> held;
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
			(void)held.push_back(note_edit::span_of(*press));
		}
	}
	const HostNoteWrites::Nudged nudged = HostNoteWrites::nudge_spans(std::span{held.begin(), held.end()}, offset);
	if (nudged.error != Error::NONE) {
		return std::unexpected(nudged.error);
	}
	return nudged.moved;
}

void forget_held_note_expression(uint8_t slot) {
	HostNoteWrites::forget_expression(slot);
}

void begin_held_notes_ride() {
	HostNoteWrites::begin_ride();
}

void end_held_notes_ride(project::ClipAddress clip) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	if (found != nullptr && found->type == ClipType::INSTRUMENT) {
		HostNoteWrites::end_ride(*static_cast<::InstrumentClip*>(found));
	}
}

} // namespace deluge::gui::shell_host
