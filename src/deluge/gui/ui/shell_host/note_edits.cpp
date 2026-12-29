/// @file
/// @brief The host's NoteEdits: reads by address from the song's rows and notes, and the note and row value turns.
///        A turn reads or changes as its caller says (`services/note_turns.h` decides, and shows what it reads): the
///        value from the model's turn queries, the Edit, and the held presses following their notes.
///
/// The squares under the held presses, as the clip screen last read them, are kept here (`read_press_squares`); the
/// pads redrawn after a turn are the clip root's (`redraw_clip_grid`).

#include "ui/scenes/bind/ports/note_edits.h"
#include "base/error.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/clip_screen.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_host/note_writes.h"

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/ui.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/note_params.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/error_code.h"

#include "base/error.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/note_edits.h"
import std.compat;
import deluge.serialization.value;

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief Each press slot's square as the clip screen last read it (`read_press_squares`).
std::array<PressSquare, note_edit::kSlots> press_squares{};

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
	const int32_t first = row->notes().first_at_or_after(static_cast<int32_t>(span.pos));
	const Note* note = row->notes().try_get(first);
	if (note == nullptr || !note_edit::in_span(note->pos, span)) {
		return std::nullopt;
	}
	return SpanNotes{.row = row, .first = first};
}

/// @brief The first note @p span reaches; null with none.
[[nodiscard]] Note* first_note(const project::NoteSpan& span) {
	const std::optional<SpanNotes> notes = notes_of(span);
	return notes.has_value() ? notes->row->write_notes().try_get(notes->first) : nullptr;
}

/// @brief The row @p row names, when it has one: a `PitchRow` has none.
[[nodiscard]] const ::NoteRow* existing_row(const project::RowAddress& row) {
	const auto* address = std::get_if<project::NoteRowAddress>(&row);
	if (address == nullptr || currentSong == nullptr) {
		return nullptr;
	}
	return deluge::bridge::row_at(*currentSong, *address);
}

/// @brief The mean velocity of the notes @p span holds, as the clip screen reads a square; none when it holds none.
[[nodiscard]] std::optional<uint8_t> span_mean_velocity(const project::NoteSpan& span) {
	const std::optional<SpanNotes> found = notes_of(span);
	if (!found.has_value()) {
		return std::nullopt;
	}
	uint32_t sum = 0;
	uint32_t count = 0;
	int32_t index = found->first;
	for (Note* note = found->row->write_notes().try_get(index); note != nullptr && note_edit::in_span(note->pos, span);
	     note = found->row->write_notes().try_get(++index)) {
		sum += note->velocity;
		++count;
	}
	return count != 0 ? std::optional{note_edit::mean_velocity(sum, count)} : std::nullopt;
}

/// @brief The velocity a held press on @p span shows: its square's mean as the clip screen last read it, else the
///        press's own; none when no press holds the span.
[[nodiscard]] std::optional<uint8_t> held_velocity(const project::NoteSpan& span) {
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		const std::optional<note_edit::Press> press = note_edit::at(slot);
		if (!press.has_value() || note_edit::span_of(*press) != span) {
			continue;
		}
		if (!press_squares[slot].velocity.has_value()) {
			// A square holding several notes shows their mean, as the clip screen reads it. With no press down, a
			// remembered square whose notes have gone shows nothing.
			const std::optional<uint8_t> mean = span_mean_velocity(span);
			if (press->blurred || (!mean.has_value() && note_edit::count() == 0)) {
				return mean;
			}
		}
		return press_squares[slot].velocity.value_or(press->velocity);
	}
	return std::nullopt;
}

/// @brief Whether the menu's note-row editor lies over the root.
[[nodiscard]] bool menu_row_editor_owns() {
	return note_edit::owner() == note_edit::Surface::MENU_NOTE_ROW;
}

/// @brief What a turn acts on, one entry per span it was given: a copy of the held press that reaches the span, or the
///        span's notes as the current clip holds them (an entry whose notes have gone is empty).
struct Targets {
	std::array<std::optional<note_edit::Press>, note_edit::kSlots> presses{};
	/// The slot of the held press each entry copies; none for an entry read from the clip.
	std::array<std::optional<uint8_t>, note_edit::kSlots> slots{};
};

/// @return The targets for @p notes, at most `note_edit::kSlots` of them.
[[nodiscard]] Targets targets_for(std::span<const project::NoteSpan> notes) {
	Targets targets;
	const ::InstrumentClip* clip = currentSong != nullptr ? getCurrentInstrumentClip() : nullptr;
	if (clip == nullptr) {
		return targets;
	}
	const project::ClipId current{clip->id()};
	std::array<bool, note_edit::kSlots> copied{};
	for (size_t i = 0; i < notes.size() && i < note_edit::kSlots; ++i) {
		const project::NoteSpan& span = notes[i];
		// a held press that reaches the span: its copy, put back after the turn
		for (uint8_t slot = 0; slot < note_edit::kSlots && !targets.slots[i].has_value(); slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (press && !copied[slot] && note_edit::span_of(*press) == span) {
				targets.presses[i] = press;
				targets.slots[i] = slot;
				copied[slot] = true;
			}
		}
		if (targets.slots[i].has_value() || span.row.clip != current) {
			continue;
		}
		// otherwise the span's notes as the current clip holds them: the first note's params, a square's mean velocity
		const std::optional<SpanNotes> found = notes_of(span);
		if (!found.has_value()) {
			continue;
		}
		uint32_t velocity_sum = 0;
		uint32_t note_count = 0;
		int32_t index = found->first;
		for (Note* note = found->row->write_notes().try_get(index);
		     note != nullptr && note_edit::in_span(note->pos, span);
		     note = found->row->write_notes().try_get(++index)) {
			velocity_sum += note->velocity;
			++note_count;
		}
		Note& first = *found->row->write_notes().try_get(found->first);
		targets.presses[i] = note_edit::Press{
		    .row = span.row,
		    .blurred = span.length > 0,
		    .pos = span.pos,
		    .length = span.length > 0 ? span.length : static_cast<uint32_t>(first.length),
		    .velocity = note_edit::mean_velocity(velocity_sum, note_count),
		    .probability = static_cast<uint8_t>(first.probability),
		    .iterance = first.iterance,
		    .fill = static_cast<project::FillMode>(first.fill),
		};
	}
	return targets;
}

/// @brief The held presses' copies in @p targets put back in their slots; an entry read from the clip is read again by
///        each turn.
void store(const Targets& targets) {
	for (size_t i = 0; i < note_edit::kSlots; i++) {
		if (targets.presses[i].has_value() && targets.slots[i].has_value()) {
			note_edit::update(*targets.slots[i], *targets.presses[i]);
		}
	}
}

/// @brief The note @p press's span starts at, on its row of @p clip; null with no row or no note there.
[[nodiscard]] Note* note_under(::InstrumentClip& clip, const note_edit::Press& press) {
	::NoteRow* row =
	    press.row.clip == project::ClipId{clip.id()} ? clip.find_row(press.row.row) : static_cast<::NoteRow*>(nullptr);
	return row != nullptr ? row->write_notes().try_get(row->notes().first_at_or_after(static_cast<int32_t>(press.pos)))
	                      : nullptr;
}

/// @return A press's own value of @p param: a probability with its latch bit, an iterance packed, a fill mode.
[[nodiscard]] int32_t press_value(const note_edit::Press& press, project::NoteParam param) {
	switch (param) {
	case project::NoteParam::PROBABILITY:
		return press.probability;
	case project::NoteParam::ITERANCE:
		return static_cast<int32_t>(press.iterance.packed());
	case project::NoteParam::FILL:
		return std::to_underlying(press.fill);
	case project::NoteParam::VELOCITY:
		break;
	}
	return press.velocity;
}

/// @brief @p press keeps @p turn's value of @p param: the leftmost's own, a latch to it on the other one-note presses'
///        probability.
void set_press_value(note_edit::Press& press, project::NoteParam param, const deluge::edits::NoteParamTurn& turn) {
	switch (param) {
	case project::NoteParam::PROBABILITY:
		press.probability = static_cast<uint8_t>(
		    turn.latch_others && !press.blurred && static_cast<int32_t>(press.pos) != turn.leftmost ? turn.value | 128
			                                                                                        : turn.value);
		return;
	case project::NoteParam::ITERANCE:
		press.iterance = project::Iterance::from_packed(turn.value);
		return;
	case project::NoteParam::FILL:
		press.fill = static_cast<project::FillMode>(turn.value);
		return;
	case project::NoteParam::VELOCITY:
		return;
	}
}

/// @brief A turn on held presses whose notes are gone, from the values they were pressed with: one press's own, else
///        the leftmost one-note press's (a square's press holds no value of its own).
/// @return The turn; none with no such press.
[[nodiscard]] std::optional<deluge::edits::NoteParamTurn>
held_press_turn(::InstrumentClip& clip, std::span<const std::optional<note_edit::Press>> presses,
                const project::NoteParamChange& change, bool changes) {
	const auto held = std::ranges::count_if(presses, [](const auto& press) { return press.has_value(); });
	const note_edit::Press* from = nullptr;
	for (const std::optional<note_edit::Press>& press : presses) {
		if (press.has_value() && !press->blurred && (from == nullptr || press->pos < from->pos)) {
			from = &*press;
		}
	}
	if (from == nullptr) {
		return std::nullopt;
	}
	return deluge::edits::note_value_turn(clip, press_value(*from, change.param), static_cast<int32_t>(from->pos),
	                                      held == 1, change, changes);
}

/// @return @p seen once the turn has also seen a note of @p velocity: that velocity when it had seen none, the same
///         when equal, else mixed.
[[nodiscard]] bind::SeenVelocity seen_velocity(bind::SeenVelocity seen, uint8_t velocity) {
	if (!seen.has_value()) {
		return bind::SeenVelocity{velocity};
	}
	const auto* one = std::get_if<uint8_t>(&*seen);
	return one != nullptr && *one == velocity ? seen : bind::SeenVelocity{bind::MixedVelocities{}};
}

/// @brief A velocity turn of @p offset detents on the notes @p notes reach: read, or changed (one SetNoteParams) when
///        @p write says. The held presses take the velocity their notes now have, so a held note auditions at it, and
///        the instrument's default velocity follows the one read.
/// @return The velocity read.
bind::SeenVelocity turn_velocity(std::span<const project::NoteSpan> notes, int32_t offset, bind::TurnWrite write) {
	Targets targets = targets_for(notes);
	const bool changes = write == bind::TurnWrite::Change;
	if (changes) {
		deluge::edits::SetNoteParams edit{notes, {.param = project::NoteParam::VELOCITY, .offset = offset}};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		if (deluge::edits::apply(ctx, edit,
		                         deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT,
		                                                    .addition = ActionAddition::ALLOWED,
		                                                    .require_step = true})
		    != Error::NONE) {
			return std::nullopt;
		}
	}

	bind::SeenVelocity shown;
	for (size_t i = 0; i < note_edit::kSlots; i++) {
		if (!targets.presses[i].has_value()) {
			continue;
		}
		note_edit::Press& press = *targets.presses[i];
		press.delete_on_release = false;
		if (press.blurred) {
			// a square of several notes: the press takes their mean, so it auditions at what they now play
			const project::NoteSpan span = note_edit::span_of(press);
			uint32_t sum = 0;
			uint32_t count = 0;
			if (const std::optional<SpanNotes> found = notes_of(span)) {
				int32_t index = found->first;
				for (Note* note = found->row->write_notes().try_get(index);
				     note != nullptr && note_edit::in_span(note->pos, span);
				     note = found->row->write_notes().try_get(++index)) {
					shown = seen_velocity(shown, static_cast<uint8_t>(note->velocity));
					sum += note->velocity;
					++count;
				}
			}
			if (count != 0) {
				press.velocity = note_edit::mean_velocity(sum, count);
			}
		}
		else {
			if (changes) {
				press.velocity = static_cast<uint8_t>(std::clamp<int32_t>(press.velocity + offset, 1, 127));
			}
			shown = seen_velocity(shown, press.velocity);
		}
		// A read square shows the turned notes' velocity; an unread one stays unread
		if (const std::optional<uint8_t> slot = targets.slots[i]; slot && press_squares[*slot].velocity) {
			press_squares[*slot].velocity = press.velocity;
		}
		redraw_clip_grid(0xFFFFFFFF, 0);
	}
	store(targets);

	// new notes take the velocity shown; a turn that saw no note leaves the default at 0, as main's does
	if (!shown.has_value()) {
		getCurrentInstrument()->setDefaultVelocity(0);
	}
	else if (const auto* velocity = std::get_if<uint8_t>(&*shown)) {
		getCurrentInstrument()->setDefaultVelocity(*velocity);
	}
	auditions().reassess_all(current_audition_clip());
	return shown;
}

/// @brief A probability, iterance or fill turn on the notes @p notes reach: read, or changed (one SetNoteParams) when
///        @p write says. Held presses whose notes are gone turn their own values, in a step of no change.
/// @return The value read after the turn; none with no held press to turn, or a refused change.
std::optional<bind::TurnValue> turn_note_params(std::span<const project::NoteSpan> notes,
                                                const project::NoteParamChange& change, bind::TurnWrite write) {
	Targets targets = targets_for(notes);
	if (std::ranges::none_of(targets.presses, [](const auto& target) { return target.has_value(); })) {
		return std::nullopt;
	}
	for (auto& target : targets.presses) {
		if (target.has_value()) {
			target->delete_on_release = false;
		}
	}
	::InstrumentClip* clip = getCurrentInstrumentClip();
	const bool changes = write == bind::TurnWrite::Change;
	std::optional<deluge::edits::NoteParamTurn> turn = deluge::edits::note_param_turn(*clip, notes, change, changes);
	if (!turn) {
		turn = held_press_turn(*clip, targets.presses, change, changes);
		if (!turn) {
			store(targets);
			return std::nullopt;
		}
		if (changes) {
			if (actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED) == nullptr) {
				store(targets);
				return std::nullopt;
			}
			for (auto& target : targets.presses) {
				if (target.has_value()) {
					set_press_value(*target, change.param, *turn);
				}
			}
		}
	}
	else if (changes) {
		deluge::edits::SetNoteParams edit{notes, change};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		if (deluge::edits::apply(ctx, edit,
		                         deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT,
		                                                    .addition = ActionAddition::ALLOWED,
		                                                    .require_step = true})
		    != Error::NONE) {
			store(targets);
			return std::nullopt;
		}
		// the presses take their notes' values, which the menu's editor and the next turn read
		for (auto& target : targets.presses) {
			Note* note = target.has_value() ? note_under(*clip, *target) : nullptr;
			if (note == nullptr) {
				continue;
			}
			target->probability = note->probability;
			target->iterance = note->iterance;
			target->fill = static_cast<project::FillMode>(note->fill);
		}
		// the menu's editor may have edited notes across rows: the whole grid shows them
		if (deluge::gui::ui::noteEditorOpen()) {
			redraw_clip_grid(0xFFFFFFFF, 0);
		}
	}
	store(targets);
	return bind::TurnValue{.value = turn->shown, .latched = turn->latched};
}

/// @brief A row param turn on @p row: read, or changed (one SetRowParams, which makes a pitch's row) when @p write
///        says. In the menu's row editor a held turn extends its step; elsewhere a turn joins the step only while no
///        time has passed.
/// @return The row's value after it; none for a row the clip does not hold and cannot make, or a refused change; the
///         error when the change ran out of memory.
std::expected<std::optional<int32_t>, Error> turn_row(const project::RowAddress& row,
                                                      const project::RowParamChange& change, bind::TurnWrite write) {
	const bool in_row_editor = menu_row_editor_owns();
	const bool changes = write == bind::TurnWrite::Change;
	const std::optional<deluge::bridge::RowTarget> existing = row_for_edit(row, /*create=*/false);
	const auto* pitch = std::get_if<project::PitchRow>(&row);
	const ::InstrumentClip* clip = currentSong != nullptr ? getCurrentInstrumentClip() : nullptr;
	const bool makes = pitch != nullptr && clip != nullptr && pitch->clip == project::ClipId{clip->id()}
	                   && clip->output->type != OutputType::KIT;
	if (!existing.has_value() && !makes) {
		return std::nullopt; // a row the clip does not hold, and cannot make
	}
	int32_t value = 0;
	if (changes) {
		deluge::edits::SetRowParams edit{row, change};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const deluge::edits::StepOpening opening{
		    .type = ActionType::NOTE_EDIT,
		    .addition = in_row_editor ? ActionAddition::ALLOWED : ActionAddition::ALLOWED_ONLY_IF_NO_TIME_PASSED,
		    .require_step = true};
		if (const Error error = deluge::edits::apply(ctx, edit, opening); error != Error::NONE) {
			if (error == Error::INSUFFICIENT_RAM) {
				return std::unexpected{error};
			}
			return std::nullopt;
		}
		const std::optional<deluge::bridge::RowTarget> changed = row_for_edit(row, /*create=*/false);
		if (!changed.has_value()) {
			return std::nullopt;
		}
		if (!existing.has_value()) {
			follow_made_row(*pitch, changed->address.row);
		}
		value = deluge::edits::row_param_value(*changed->row, change.param);
	}
	else {
		// a pitch with no row yet shows the values its row would start with
		int32_t current = std::to_underlying(project::FillMode::OFF);
		if (existing.has_value()) {
			current = deluge::edits::row_param_value(*existing->row, change.param);
		}
		else if (change.param == project::RowParam::PROBABILITY) {
			current = project::kProbabilityValueCount;
		}
		else if (change.param == project::RowParam::ITERANCE) {
			current = static_cast<int32_t>(project::kIteranceOff.packed());
		}
		value = deluge::edits::row_param_turn(current, change, /*changes=*/false);
	}
	return value;
}

class HostNoteEdits final : public bind::NoteEdits {
public:
	[[nodiscard]] std::optional<uint8_t> velocity(project::NoteSpan notes) const override {
		// a held press shows the square the clip screen read for it, which a turn through the press keeps current
		if (const std::optional<uint8_t> held = held_velocity(notes)) {
			return held;
		}
		// notes the span no longer holds (a remembered square whose note went) leave the value unread
		return span_mean_velocity(notes);
	}

	[[nodiscard]] std::optional<uint8_t> probability(project::NoteSpan notes) const override {
		Note* note = first_note(notes);
		return note != nullptr ? std::optional{static_cast<uint8_t>(note->probability)} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::Iterance> iterance(project::NoteSpan notes) const override {
		Note* note = first_note(notes);
		return note != nullptr ? std::optional{note->iterance} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::FillMode> fill(project::NoteSpan notes) const override {
		Note* note = first_note(notes);
		return note != nullptr ? std::optional{static_cast<project::FillMode>(note->fill)} : std::nullopt;
	}

	bind::SeenVelocity turn_velocity(std::span<const project::NoteSpan> notes, int32_t offset,
	                                 bind::TurnWrite write) override {
		return shell_host::turn_velocity(notes, offset, write);
	}

	std::optional<bind::TurnValue> change_notes(std::span<const project::NoteSpan> notes,
	                                            project::NoteParamChange change, bind::TurnWrite write) override {
		if (change.param == project::NoteParam::VELOCITY) {
			return std::nullopt; // a velocity turn is `turn_velocity`'s
		}
		return turn_note_params(notes, change, write);
	}

	[[nodiscard]] std::optional<uint8_t> row_probability(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{found->note_defaults().probability} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::Iterance> row_iterance(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{found->note_defaults().iterance} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::FillMode> row_fill(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{static_cast<project::FillMode>(found->note_defaults().fill)}
		                        : std::nullopt;
	}

	[[nodiscard]] std::optional<project::SequenceDirection> row_direction(project::RowAddress row) const override {
		const ::NoteRow* found = existing_row(row);
		return found != nullptr ? std::optional{found->sequenceDirectionMode()} : std::nullopt;
	}

	std::expected<std::optional<bind::TurnValue>, bind::ErrorCode>
	change_row(project::RowAddress row, project::RowParamChange change, bind::TurnWrite write) override {
		const std::expected<std::optional<int32_t>, Error> value = turn_row(row, change, write);
		if (!value.has_value()) {
			return std::unexpected{bind::ErrorCode{.code = static_cast<int16_t>(value.error())}};
		}
		if (!value->has_value()) {
			return std::optional<bind::TurnValue>{};
		}
		// a row's fill changes which of its notes fill mode plays, which the grid shows
		if (change.param == project::RowParam::FILL && currentSong->isFillModeActive()) {
			redraw_clip_grid();
		}
		return std::optional{bind::TurnValue{.value = **value}};
	}

	void set_row_direction(project::RowAddress row, project::SequenceDirection direction) override {
		// The row is made directly, before the setting is written, as main makes it
		const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/true);
		if (!target.has_value()) {
			return;
		}
		deluge::edits::noteRowSettingFor(
		    *target->row, *target->clip, "sequenceDirection",
		    deluge::serialization::Value::make_text(std::string{deluge::project::to_string(direction)}));
	}
};

} // namespace

bind::NoteEdits& note_edits() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteEdits host;
	return host;
}

bool set_note_velocities(project::NoteRowAddress row, std::vector<deluge::edits::SetNoteVelocities::Entry>&& entries) {
	if (currentSong == nullptr) {
		return false;
	}
	deluge::edits::SetNoteVelocities edit{row, std::move(entries)};
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	return deluge::edits::apply(ctx, edit,
	                            deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT,
	                                                       .addition = ActionAddition::ALLOWED,
	                                                       .require_step = true})
	       == Error::NONE;
}

void read_press_squares(::NoteRow& row, int32_t length, uint8_t y) {
	std::array<SquareInfo, kDisplayWidth> squares{};
	row.getRowSquareInfo(length, song_clip_timeline().square_edges(), squares);
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot);
		    press && press->y == y && press->x < kDisplayWidth) {
			const SquareInfo& square = squares[press->x];
			press_squares[slot] = {
			    .velocity = square.isValid ? std::optional{static_cast<uint8_t>(square.averageVelocity)} : std::nullopt,
			    .has_note = square.firstNote != nullptr};
		}
	}
}

PressSquare press_square(uint8_t slot) {
	return press_squares[slot];
}

void forget_press_square(uint8_t slot) {
	press_squares[slot] = {};
}

void end_edit_press(uint8_t slot) {
	if (gui::ui::note_edit::release(slot).has_value()) {
		forget_press_square(slot);
		forget_held_note_expression(slot);
	}
}

void forget_ended_presses() {
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (!note_edit::at(slot).has_value()) {
			forget_press_square(slot);
			forget_held_note_expression(slot);
		}
	}
}

void close_edit_presses_if_none() {
	if (gui::ui::note_edit::count() == 0) {
		deluge::gui::shell_host::set_mod_region();
		exitUIMode(UI_MODE_NOTES_PRESSED);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
	}
}

} // namespace deluge::gui::shell_host
