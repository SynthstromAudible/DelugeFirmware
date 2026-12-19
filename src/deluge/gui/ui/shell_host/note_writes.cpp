/// @file
/// @brief The host's NoteWrites and the clip grid's edit pads on the same bodies: a press's square (placed, extended
///        or read), a tail press, a release's removal and the held notes' nudge, on the rows the presses name; the
///        held notes' semitone move and their ride on the clip view's scroll, each one `MoveNotes` that carries the
///        presses to where their notes went.

#include "ui/scenes/bind/ports/note_writes.h"
#include "base/error.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/clip_screen.h"
#include "gui/ui/shell_host/error_code.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "model/song/note_spelling.h"

#include "base/fixed_vector.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_note_mode.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/edits/add_note.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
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
#include "modulation/action/action_type.h"
#include "modulation/params/param_manager.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "ui/scenes/bind/ports/error_code.h"

#include "base/error.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "model/edits/edit.h"
#include "modulation/action/action_type.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"
import std.compat;

import deluge.music.western;

namespace deluge::gui::shell_host {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

namespace {

/// @brief The note readout the clip views show a held value in (`services/note_readout.h`).
[[nodiscard]] deluge::ui::scenes::services::NoteReadout& readout() {
	return deluge::gui::ui::shared_note_edit_session().readout();
}

/// @brief Where a press places its note and how long: the square's start, or 0 where a time-synced sample's note on
///        an empty row first makes the row (or the clip) its length.
struct PressLength {
	uint32_t start = 0;
	uint32_t length = 0;
	std::optional<int32_t> stretch_to;
};

/// @brief The note a press on the square [@p start, @p start + @p width) of @p target's row places: the square's
///        width; a time-synced sample's, the loop's length halved while even then doubled past the sample's; a kit's
///        cut or looping sample's, its length; never past the clip's wrap-edit level.
PressLength press_length(const bridge::RowTarget& target, uint32_t start, uint32_t width) {
	::InstrumentClip& clip = *target.clip;
	::NoteRow& note_row = *target.row;
	const int32_t effective_length = bridge::loop_length_of(target);
	PressLength out{.start = start, .length = width};
	Sound* sound = nullptr;
	ParamManagerForTimeline* param_manager = nullptr;
	if (clip.output->type == OutputType::SYNTH) {
		sound = static_cast<SoundInstrument*>(clip.output);
		param_manager = &clip.paramManager;
	}
	else if (clip.output->type == OutputType::KIT && note_row.drum != nullptr
	         && note_row.drum->type == DrumType::SOUND) {
		sound = static_cast<SoundDrum*>(note_row.drum);
		param_manager = &note_row.paramManager;
	}
	if (sound != nullptr) {
		const int32_t y_note = clip.output->type == OutputType::KIT ? 60 : note_row.y();
		uint32_t sample_length = sound->hasAnyTimeStretchSyncing(param_manager, true, y_note);
		if (sample_length != 0) {
			const uint32_t sample_ticks = (static_cast<uint64_t>(sample_length) << 32)
			                              / currentSong->project.transport.samples_per_timer_tick_big;
			uint32_t desired = effective_length;
			while ((desired & 1) == 0) {
				desired >>= 1;
			}
			while (desired * 1.41 < sample_ticks) {
				desired <<= 1;
			}
			if (note_row.hasNoNotes() && !clip.wrapEditing && desired > static_cast<uint32_t>(effective_length)) {
				out.start = 0;
				out.stretch_to = static_cast<int32_t>(desired);
			}
			out.length = desired;
		}
		else if (clip.output->type == OutputType::KIT) {
			bool any_looping = false;
			sample_length = sound->hasCutOrLoopModeSamples(param_manager, y_note, &any_looping);
			if (sample_length != 0) {
				out.length =
				    any_looping
				        ? static_cast<uint32_t>((static_cast<uint64_t>(sample_length) << 32)
				                                / currentSong->project.transport.samples_per_timer_tick_big)
				        : static_cast<uint32_t>(
				              static_cast<int32_t>((sample_length - 2) / currentSong->getTimePerTimerTickFloat()) + 1);
			}
		}
		out.length = std::max(out.length, width);
	}
	out.length = std::min(out.length, clip.getWrapEditLevel());
	return out;
}

/// @brief @p kind as the port names it.
bind::SquarePress square_press_of(SquarePress kind) {
	switch (kind) {
	case SquarePress::PLACED:
		return bind::SquarePress::Placed;
	case SquarePress::HEAD:
		return bind::SquarePress::Head;
	case SquarePress::BLURRED:
		return bind::SquarePress::Blurred;
	case SquarePress::TAIL:
		return bind::SquarePress::Tail;
	case SquarePress::EXTENDED:
		return bind::SquarePress::Extended;
	}
	return bind::SquarePress::Placed;
}

/// @brief After a nudge moved the held notes: with one press, the knobs on its note's region; with several, on the
///        whole clip; the playing clip's events and automation read again.
void knobs_on_held_note() {
	::InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return;
	}
	std::optional<note_edit::Press> single;
	if (note_edit::count() == 1) {
		for (uint8_t slot = 0; slot < note_edit::kSlots && !single; slot++) {
			single = note_edit::at(slot);
		}
	}
	bool region_set = false;
	if (single) {
		const std::optional<bridge::RowTarget> target =
		    bridge::row_target(*currentSong, note_edit::span_of(*single).row);
		Note* note =
		    target ? target->row->notes.tryGet(target->row->notes.firstAtOrAfter(static_cast<int32_t>(single->pos)))
			       : nullptr;
		if (note != nullptr && note->pos == static_cast<int32_t>(single->pos)) {
			deluge::gui::shell_host::set_mod_region(
			    note->pos, bridge::distance_to_next_note(*currentSong, *clip, *target->row, *note), target->address);
			region_set = true;
		}
	}
	if (!region_set) {
		deluge::gui::shell_host::set_mod_region();
	}
	if (playbackHandler.isEitherClockActive() && currentSong->isClipActive(clip)) {
		deluge::playback::MoveSection section{"HostNoteWrites::nudge_held"};
		bridge::reread_after_note_move(*currentSong, *clip);
	}
}

/// Per press slot, the whole MPE of the note a ride or move found no place for, or whose new gap cut its MPE short:
/// put down with the note on the press's next move. Dropped when the press ends.
PLACE_SDRAM_BSS constinit std::array<deluge::edits::StolenExpression, note_edit::kSlots> left_behind;

/// @brief A held-note semitone move that ran: the last held note's new pitch, and the error a press met.
struct HeldMove {
	int16_t shown_pitch = 0;
	std::optional<Error> error;
};

} // namespace

/// @brief The host's NoteWrites, which runs the instrument clip view's press bookkeeping.
class HostNoteWrites final : public bind::NoteWrites {
public:
	std::expected<std::optional<bind::PlacedNote>, bind::ErrorCode>
	place(project::RowAddress row, uint32_t pos, uint32_t length, std::optional<uint8_t> velocity) override {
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
		const int32_t row_length =
		    existing.has_value() ? deluge::bridge::loop_length_of(*existing) : clip->loopLength();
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
		if (error == Error::INSUFFICIENT_RAM) {
			return std::unexpected(error_code(error));
		}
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

	std::expected<bool, bind::ErrorCode> nudge(std::span<const project::NoteSpan> notes, int32_t offset) override {
		const Nudged nudged = nudge_spans(notes, offset);
		end_step(ActionType::NOTE_NUDGE);
		if (nudged.error != Error::NONE) {
			return std::unexpected(error_code(nudged.error));
		}
		return nudged.moved;
	}

	std::optional<bind::SemitoneMove> move_by_semitone(std::span<const project::NoteSpan> notes,
	                                                   int8_t offset) override {
		::InstrumentClip* clip = current_melodic_clip();
		const std::optional<base::FixedVector<uint8_t, bind::kMaxMovedNotes>> slots = held_slots(notes);
		if (clip == nullptr || !slots.has_value()) {
			return std::nullopt;
		}
		std::optional<HeldMove> ran;
		std::optional<bind::MovedNotes> moved = moved_by(*slots, [&] { ran = move_held_by_semitone(*clip, offset); });
		if (!ran.has_value()) {
			return std::nullopt;
		}
		// A chord keyboard names its chord, not the note
		const bool chords = clip->onKeyboardScreen
		                    && (clip->keyboardState.layout == project::KeyboardLayout::ChordLibrary
		                        || clip->keyboardState.layout == project::KeyboardLayout::Chord);
		return bind::SemitoneMove{.moved = std::move(moved),
		                          .shown = chords ? std::nullopt
		                                          : std::optional{bind::NoteShown{
		                                                .note_code = ran->shown_pitch,
		                                                .sharps = songSpelling() == music::western::Spelling::Sharps}},
		                          .error = ran->error.transform([](Error e) { return error_code(e); })};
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

	std::expected<std::optional<bind::SquareHold>, bind::ErrorCode>
	press_square(project::NoteRowAddress row, uint32_t start, uint32_t end, bool extend_previous) override {
		const std::optional<bridge::RowTarget> target =
		    currentSong != nullptr ? bridge::row_target(*currentSong, row) : std::nullopt;
		if (!target) {
			return std::nullopt;
		}
		const int32_t effective_length = bridge::loop_length_of(*target);
		if (static_cast<int32_t>(start) >= effective_length) {
			return std::nullopt;
		}
		const uint32_t width = std::min(end, static_cast<uint32_t>(effective_length)) - start;
		const PressLength sized = press_length(*target, start, width);
		const std::optional<SquarePress> kind =
		    shell_host::press_square(row, static_cast<int32_t>(sized.start), static_cast<int32_t>(width),
			                         static_cast<int32_t>(sized.length), extend_previous, sized.stretch_to);
		// The notes the press reaches, found again after any write.
		const std::optional<bridge::RowTarget> after = bridge::row_target(*currentSong, row);
		if (!kind.has_value() || !after) {
			return std::unexpected(error_code(Error::INSUFFICIENT_RAM));
		}
		::NoteRow& note_row = *after->row;
		const edits::Square reached =
		    edits::classify_square(note_row, bridge::loop_length_of(*after), sized.start, width, /*allow_tails=*/true);
		const auto note_at = [&](int32_t pos) {
			Note* found = note_row.notes.tryGet(note_row.notes.firstAtOrAfter(pos));
			return found != nullptr && found->pos == pos ? found : nullptr;
		};
		Note* first =
		    *kind == SquarePress::PLACED ? note_at(static_cast<int32_t>(sized.start)) : note_at(reached.first);
		Note* last = *kind == SquarePress::PLACED ? first : note_at(reached.last);
		if (first == nullptr || last == nullptr) {
			return std::unexpected(error_code(Error::INSUFFICIENT_RAM));
		}
		return bind::SquareHold{.kind = square_press_of(*kind),
		                        .start = sized.start,
		                        .width = width,
		                        .first = static_cast<uint32_t>(first->pos),
		                        .last = static_cast<uint32_t>(last->pos),
		                        .last_length = static_cast<uint32_t>(last->getLength()),
		                        .velocity = static_cast<uint8_t>(first->getVelocity()),
		                        .probability = static_cast<uint8_t>(first->getProbability()),
		                        .iterance = first->getIterance(),
		                        .fill = static_cast<project::FillMode>(first->getFill())};
	}

	std::optional<uint32_t> press_tail(project::NoteRowAddress row, bool blurred, uint32_t pos, uint32_t length,
	                                   uint32_t square_start, uint32_t square_end) override {
		const std::optional<bridge::RowTarget> target =
		    currentSong != nullptr ? bridge::row_target(*currentSong, row) : std::nullopt;
		if (!target) {
			return std::nullopt;
		}
		const uint32_t width =
		    std::min(square_end, static_cast<uint32_t>(bridge::loop_length_of(*target))) - square_start;
		const std::optional<int32_t> length_after =
		    shell_host::press_tail(row, blurred, static_cast<int32_t>(pos), static_cast<int32_t>(length),
			                       static_cast<int32_t>(square_start), static_cast<int32_t>(width));
		if (length_after.has_value()) {
			if (target->clip->output->type == OutputType::KIT) {
				select_drum(target->row->drum);
			}
			// the presses on this row read their squares again, as the clip screen does after a tail press
			for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
				if (const std::optional<note_edit::Press> press = note_edit::at(slot); press && press->row == row) {
					shell_host::read_press_squares(*target->row, bridge::loop_length_of(*target), press->y);
					break;
				}
			}
		}
		return length_after.transform([](int32_t l) { return static_cast<uint32_t>(l); });
	}

	std::expected<bool, bind::ErrorCode> nudge_held(int32_t offset) override {
		std::array<std::optional<uint32_t>, note_edit::kSlots> before{};
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
				before[slot] = press->pos;
			}
		}
		const std::expected<bool, Error> nudged = nudge_held_notes(offset);
		// Under the note-row editor, a press whose note left its square reads its squares again, and a menu below the
		// row editor's root goes up a level
		if (deluge::gui::ui::activeNoteMode() == deluge::gui::ui::NoteModeKind::NoteRowEditor) {
			for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
				const std::optional<note_edit::Press> press = note_edit::at(slot);
				if (!press || before[slot] == press->pos) {
					continue;
				}
				const std::optional<bridge::RowTarget> target =
				    currentSong != nullptr ? bridge::row_target(*currentSong, press->row) : std::nullopt;
				if (!target) {
					continue;
				}
				read_press_squares(*target->row, bridge::loop_length_of(*target), press->y);
				if (!deluge::gui::ui::noteModeCurrentMenuItemIs(deluge::gui::ui::NoteModeMenuItem::NoteRowEditorRoot)
				    && !deluge::gui::shell_host::press_square(slot).has_note) {
					deluge::gui::ui::noteModeGoUpOneLevel();
				}
			}
		}
		if (!nudged.has_value()) {
			return std::unexpected(error_code(nudged.error()));
		}
		if (offset != 0) {
			knobs_on_held_note();
		}
		return *nudged;
	}

	/// @brief Drop the MPE kept for the press in @p slot, whose press begins or ends.
	static void forget_expression(uint8_t slot) {
		if (slot < note_edit::kSlots) {
			left_behind[slot] = {};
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
	/// @return The error a press met: its note found no row (no room).
	static std::optional<Error> end_ride(::InstrumentClip& clip) {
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
				                 .expression = std::move(left_behind[slot])});
			}
		}
		deluge::edits::MoveNotes edit{{.clip_id = clip.id()}, std::move(moves)};
		apply_moves(edit, step);
		size_t moved = 0;
		std::optional<Error> error;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value()) {
				continue;
			}
			const deluge::edits::MovedNote landed = press->delete_on_scroll
			                                            ? take_result(edit, moved++, *press, to[slot], slot, step)
			                                            : land_noteless(*press, to[slot], slot, step);
			const std::optional<Error> carried = carry(slot, landed, std::nullopt, /*no_row_is_error=*/!kit);
			error = error.has_value() ? error : carried;
		}
		close_edit_presses_if_none();
		return error;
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
	///        the in-scale row there. The old pitches' auditions stop; the new ones sound.
	/// @return The move, the last held note's new pitch with it; none when it was refused.
	static std::optional<HeldMove> move_held_by_semitone(::InstrumentClip& clip, int32_t offset) {
		offset = std::clamp<int32_t>(offset, -1, 1);
		if (offset == 0) {
			return std::nullopt;
		}
		base::FixedVector<music::western::HeldNote, note_edit::kSlots> held;
		base::FixedVector<uint8_t, note_edit::kSlots> slots;
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (!press.has_value()) {
				continue;
			}
			if (press->blurred || !press->delete_on_scroll) {
				return std::nullopt;
			}
			const std::optional<deluge::bridge::RowTarget> row = deluge::bridge::row_target(*currentSong, press->row);
			if (!row.has_value() || row->clip != &clip) {
				return std::nullopt;
			}
			(void)held.push_back({.pitch = row->row->y(),
			                      .pos = static_cast<int32_t>(press->pos),
			                      .length = static_cast<int32_t>(press->length)});
			(void)slots.push_back(slot);
		}
		if (held.empty()) {
			return std::nullopt;
		}
		// A note on the destination row overlapping the moved note's start, the row's last note wrapping round
		const auto occupied = [&](int32_t pitch, int32_t pos, int32_t /*length*/) {
			::NoteRow* row = clip.getNoteRowForYNote(pitch);
			if (row == nullptr || row->notes.empty()) {
				return false;
			}
			const int32_t loop_length = deluge::bridge::loop_length_of(clip, *row);
			const int32_t right = row->notes.firstAtOrAfter(pos + 1);
			const bool wrapping = right == 0;
			const Note& note = wrapping ? *row->notes.tryGetLast() : row->notes[right - 1];
			const int32_t left_end = note.pos + note.length - (wrapping ? loop_length : 0);
			return left_end > pos;
		};
		if (!music::western::can_move_semitone(std::span{held.begin(), held.end()}, static_cast<int8_t>(offset),
		                                       occupied)) {
			return std::nullopt;
		}

		for (const uint8_t slot : slots) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot);
			    press.has_value() && note_edit::row_velocity(press->y).has_value()) {
				audition_voices().silence(current_audition_clip(), press->y);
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
			                 .expression = std::move(left_behind[slots[i]])});
		}
		deluge::edits::MoveNotes edit{{.clip_id = clip.id()}, std::move(moves)};
		apply_moves(edit, step);
		std::optional<Error> error;
		for (size_t i = 0; i < slots.size(); i++) {
			const note_edit::Press press = *note_edit::at(slots[i]);
			const int32_t pitch = held[i].pitch + offset;
			const bool under_pad = pitch == clip.getYNoteFromYDisplay(press.y, currentSong);
			const std::optional<Error> carried =
			    carry(slots[i], take_result(edit, i, press, destination(press, pitch), slots[i], step),
				      under_pad ? std::nullopt : std::optional{static_cast<int16_t>(pitch)},
				      /*no_row_is_error=*/true);
			error = error.has_value() ? error : carried;
		}
		close_edit_presses_if_none();

		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
				auditions().reassess(current_audition_clip(), press->y);
			}
		}
		redraw_clip_grid(0xFFFFFFFF, 0);
		return HeldMove{.shown_pitch = static_cast<int16_t>(held[slots.size() - 1].pitch + offset), .error = error};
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
		left_behind[slot] = edit.take_expression(i);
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
			                                   left_behind[slot]);
		}
		return {.row = row->address, .landed = edit.added()};
	}

	/// @brief The press in @p slot carried to where its note went (@p landed), behind @p accidental's row when given,
	///        holding the note when it landed; let go when there was no row for it, which is an error (no room) when
	///        @p no_row_is_error.
	/// @return That error.
	static std::optional<Error> carry(uint8_t slot, const deluge::edits::MovedNote& landed,
	                                  std::optional<int16_t> accidental, bool no_row_is_error) {
		std::optional<note_edit::Press> press = note_edit::at(slot);
		if (!press.has_value()) {
			return std::nullopt;
		}
		if (!landed.row.has_value()) {
			let_go(slot, press->y, /*reassess=*/false);
			return no_row_is_error ? std::optional{Error::INSUFFICIENT_RAM} : std::nullopt;
		}
		press->row = *landed.row;
		press->accidental_pitch = accidental;
		press->delete_on_release = false;
		press->delete_on_scroll = landed.landed;
		note_edit::update(slot, *press);
		return std::nullopt;
	}

	/// @brief Let go of the press in @p slot on pad row @p y, its audition reassessed when @p reassess.
	static void let_go(uint8_t slot, uint8_t y, bool reassess) {
		end_edit_press(slot);
		if (reassess) {
			close_edit_presses_if_none();
			auditions().reassess(current_audition_clip(), y);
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
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	(void)actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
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
	case edits::SquareKind::EMPTY:
	case edits::SquareKind::TAIL_CUT:
	case edits::SquareKind::EXTENDABLE:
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

std::optional<Error> end_held_notes_ride(project::ClipAddress clip) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	if (found == nullptr || found->type != ClipType::INSTRUMENT) {
		return std::nullopt;
	}
	return HostNoteWrites::end_ride(*static_cast<::InstrumentClip*>(found));
}

} // namespace deluge::gui::shell_host
