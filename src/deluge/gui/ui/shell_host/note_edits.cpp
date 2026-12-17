/// @file
/// @brief The host's NoteEdits: reads by address from the song's rows and notes, and the note and row value gestures
///        whole. Every caller of a note's or a row's value change (the clip views' held-note and held-audition
///        encoders, the fill button, the menu's note and note-row editors through the port) comes here, so each turn
///        has this one body: the first-turn gate, the value from the model's turn queries, the Edit, the readout, and
///        the held presses following their notes.
///
/// The squares under the held presses, as the clip screen last read them, are kept here (`read_press_squares`); the
/// pads redrawn after a turn are the clip root's (`redraw_clip_grid`).

#include "ui/scenes/bind/ports/note_edits.h"
#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/clip_screen.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "gui/ui/shell_host/velocity_edits.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/note_popup.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "hid/display/display.h"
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
#include "util/note_editor_open.h"
#include "util/notify.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "project/topology/ids.h"
#include "serialization/value.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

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

/// @brief The mean velocity of the notes @p span holds, as the clip screen reads a square; none when it holds none.
[[nodiscard]] std::optional<uint8_t> span_mean_velocity(const project::NoteSpan& span) {
	const std::optional<SpanNotes> found = notes_of(span);
	if (!found.has_value()) {
		return std::nullopt;
	}
	uint32_t sum = 0;
	uint32_t count = 0;
	int32_t index = found->first;
	for (Note* note = found->row->notes.tryGet(index); note != nullptr && note_edit::in_span(note->pos, span);
	     note = found->row->notes.tryGet(++index)) {
		sum += note->getVelocity();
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

/// @brief Whether the menu's note editor or note-row editor lies over the root.
[[nodiscard]] bool menu_note_editor_owns() {
	const std::optional<note_edit::Surface> owner = note_edit::owner();
	return owner == note_edit::Surface::MENU_NOTE || owner == note_edit::Surface::MENU_NOTE_ROW;
}

/// @brief Whether the menu's note-row editor lies over the root.
[[nodiscard]] bool menu_row_editor_owns() {
	return note_edit::owner() == note_edit::Surface::MENU_NOTE_ROW;
}

/// @brief The readout a note turn last raised: its token and type, so the next detent finds whether it is still up.
struct NotePopup {
	deluge::base::notify::PopupToken token = 0;
	PopupType type = PopupType::GENERAL;
};
NotePopup g_note_popup;

/// @brief A readout raised, up until something takes it down.
template <typename Text>
void show_note_popup(Text text, PopupType type) {
	g_note_popup = {.token = deluge::base::notify::notice_popup(text, static_cast<uint8_t>(type), true), .type = type};
}

/// @brief Whether the clip view's note popup is still up, and of @p type.
[[nodiscard]] bool note_popup_of(PopupType type) {
	return shell_host::note_popup_type() == static_cast<uint8_t>(type);
}

/// @brief Whether a probability, iterance or fill popup is up: a turn while one is changes the value it shows.
[[nodiscard]] bool param_popup_up() {
	return note_popup_of(PopupType::PROBABILITY) || note_popup_of(PopupType::ITERANCE)
	       || note_popup_of(PopupType::FILL);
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
		for (Note* note = found->row->notes.tryGet(index); note != nullptr && note_edit::in_span(note->pos, span);
		     note = found->row->notes.tryGet(++index)) {
			velocity_sum += note->getVelocity();
			++note_count;
		}
		Note& first = *found->row->notes.tryGet(found->first);
		targets.presses[i] = note_edit::Press{
		    .row = span.row,
		    .blurred = span.length > 0,
		    .pos = span.pos,
		    .length = span.length > 0 ? span.length : static_cast<uint32_t>(first.getLength()),
		    .velocity = note_edit::mean_velocity(velocity_sum, note_count),
		    .probability = static_cast<uint8_t>(first.getProbability()),
		    .iterance = first.getIterance(),
		    .fill = static_cast<project::FillMode>(first.getFill()),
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
	return row != nullptr ? row->notes.tryGet(row->notes.firstAtOrAfter(static_cast<int32_t>(press.pos))) : nullptr;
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

/// @name The readouts: the popups a turn raises, each of its own type so the next detent finds it up
/// @{
void show_probability(int32_t probability, bool latched) {
	std::array<char, 29> buffer{};
	// a latched probability's value is its low seven bits
	const int32_t percent = (probability > project::kProbabilityValueCount ? probability & 127 : probability) * 5;
	(void)snprintf(buffer.data(), buffer.size(), latched ? "Probability %d%% latching" : "Probability %d%%",
	               static_cast<int>(percent));
	show_note_popup(std::string_view{buffer.data()}, PopupType::PROBABILITY);
}

void show_iterance(project::Iterance iterance) {
	std::array<char, 29> buffer{};
	(void)project::format_preset(iterance.preset_index(), buffer, "Iterance: ", " of ", project::Iterance::Label::LONG);
	show_note_popup(std::string_view{buffer.data()}, PopupType::ITERANCE);
}

/// @return The word the fill popup shows for @p fill.
[[nodiscard]] const char* fill_word(int32_t fill) {
	if (fill == std::to_underlying(project::FillMode::FILL)) {
		return "FILL";
	}
	if (fill == std::to_underlying(project::FillMode::NOT_FILL)) {
		return "NOT FILL";
	}
	return "OFF";
}

void show_fill(int32_t fill) {
	show_note_popup(std::string_view{fill_word(fill)}, PopupType::FILL);
}
/// @}

/// @brief A velocity turn of @p offset detents on the notes @p notes reach: shown on its first detent, changed (one
///        SetNoteParams) while a popup shows or where the turn's surface shows the velocity as it changes. The held
///        presses take the velocity their notes now have, so a held note auditions at it, and the instrument's
///        default velocity follows the one shown.
void turn_velocity(std::span<const project::NoteSpan> notes, int32_t offset) {
	Targets targets = targets_for(notes);
	// the automation view and the menu's editors show the velocity as it changes, so their first detent changes it
	const bool changes = note_popup_up() || automation_current() || menu_note_editor_owns();
	if (changes) {
		deluge::edits::SetNoteParams edit{notes, {.param = project::NoteParam::VELOCITY, .offset = offset}};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		if (deluge::edits::apply(ctx, edit,
		                         deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT,
		                                                    .addition = ActionAddition::ALLOWED,
		                                                    .require_step = true})
		    != Error::NONE) {
			return;
		}
	}

	ShownVelocity shown;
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
				for (Note* note = found->row->notes.tryGet(index);
				     note != nullptr && note_edit::in_span(note->pos, span); note = found->row->notes.tryGet(++index)) {
					shown = shown_velocity(shown, static_cast<uint8_t>(note->getVelocity()));
					sum += note->getVelocity();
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
			shown = shown_velocity(shown, press.velocity);
		}
		// A read square shows the turned notes' velocity; an unread one stays unread
		if (const std::optional<uint8_t> slot = targets.slots[i]; slot && press_squares[*slot].velocity) {
			press_squares[*slot].velocity = press.velocity;
		}
		redraw_clip_grid(0xFFFFFFFF, 0);
	}
	store(targets);

	if (deluge::gui::ui::noteModeVelocityShown()) {
		deluge::gui::ui::noteModeReadValueAgain(); // the menu's velocity value shows it
	}
	else {
		show_velocity(shown, offset);
	}
	// new notes take the velocity shown; a turn that saw no note leaves the default at 0, as main's does
	if (!shown.has_value()) {
		getCurrentInstrument()->setDefaultVelocity(0);
	}
	else if (const auto* velocity = std::get_if<uint8_t>(&*shown)) {
		getCurrentInstrument()->setDefaultVelocity(*velocity);
	}
	auditions().reassess_all(current_audition_clip());
}

/// @brief A probability, iterance or fill turn on the notes @p notes reach: shown on its first detent, changed (one
///        SetNoteParams) while its popup shows or in the menu's editor. Held presses whose notes are gone turn their
///        own values, in a step of no change.
void turn_note_params(std::span<const project::NoteSpan> notes, const project::NoteParamChange& change) {
	Targets targets = targets_for(notes);
	if (std::ranges::none_of(targets.presses, [](const auto& target) { return target.has_value(); })) {
		return;
	}
	for (auto& target : targets.presses) {
		if (target.has_value()) {
			target->delete_on_release = false;
		}
	}
	::InstrumentClip* clip = getCurrentInstrumentClip();
	const bool in_note_editor = menu_note_editor_owns();
	const bool changes = in_note_editor || param_popup_up();
	std::optional<deluge::edits::NoteParamTurn> turn = deluge::edits::note_param_turn(*clip, notes, change, changes);
	if (!turn) {
		turn = held_press_turn(*clip, targets.presses, change, changes);
		if (!turn) {
			store(targets);
			return;
		}
		if (changes) {
			if (actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED) == nullptr) {
				store(targets);
				return;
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
			return;
		}
		// the presses take their notes' values, which the menu's editor and the next turn read
		for (auto& target : targets.presses) {
			Note* note = target.has_value() ? note_under(*clip, *target) : nullptr;
			if (note == nullptr) {
				continue;
			}
			target->probability = note->getProbability();
			target->iterance = note->getIterance();
			target->fill = static_cast<project::FillMode>(note->getFill());
		}
		// the menu's editor may have edited notes across rows: the whole grid shows them
		if (deluge::gui::ui::noteEditorOpen()) {
			redraw_clip_grid(0xFFFFFFFF, 0);
		}
	}
	store(targets);
	if (in_note_editor) {
		return; // the editor shows the value
	}
	switch (change.param) {
	case project::NoteParam::PROBABILITY:
		show_probability(turn->shown, turn->latched);
		break;
	case project::NoteParam::ITERANCE:
		show_iterance(project::Iterance::from_packed(turn->shown));
		break;
	case project::NoteParam::FILL:
		show_fill(turn->shown);
		break;
	case project::NoteParam::VELOCITY:
		break;
	}
}

/// @brief A row param turn on @p row: shown on its first detent, changed (one SetRowParams, which makes a pitch's row)
///        while its popup shows or in the menu's row editor, where a held turn extends its step; elsewhere a turn
///        joins the step only while no time has passed.
/// @return The row's value after it; none for a row the clip does not hold and cannot make, or a refused change.
std::optional<int32_t> turn_row(const project::RowAddress& row, const project::RowParamChange& change) {
	const bool in_row_editor = menu_row_editor_owns();
	const bool changes = in_row_editor || param_popup_up();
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
				deluge::base::notify::notice(error);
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
	if (!in_row_editor) {
		switch (change.param) {
		case project::RowParam::PROBABILITY:
			show_probability(value, false);
			break;
		case project::RowParam::ITERANCE:
			show_iterance(project::Iterance::from_packed(value));
			break;
		case project::RowParam::FILL:
			show_fill(value);
			break;
		}
	}
	return value;
}

/// @brief @p change as its caller's surface takes it: the menu's editors stop a fill at its last mode.
[[nodiscard]] project::NoteParamChange note_change_here(project::NoteParamChange change) {
	change.wraps = !menu_note_editor_owns();
	return change;
}

/// @brief @p change as its caller's surface takes it: the menu's row editor stops a fill at its last mode.
[[nodiscard]] project::RowParamChange row_change_here(project::RowParamChange change) {
	change.wraps = !menu_row_editor_owns();
	return change;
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
		if (change.param == project::NoteParam::VELOCITY) {
			turn_velocity(notes, change.offset);
			return;
		}
		turn_note_params(notes, note_change_here(change));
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
		if (turn_row(row, row_change_here(change)).has_value() && change.param == project::RowParam::FILL
		    && currentSong->isFillModeActive()) {
			redraw_clip_grid();
		}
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

void own_note_popup(deluge::base::notify::PopupToken token) {
	if (token != 0) {
		g_note_popup = {.token = token, .type = PopupType::GENERAL};
	}
}

bool note_popup_up() {
	return deluge::base::notify::popup_up(g_note_popup.token);
}

std::optional<uint8_t> note_popup_type() {
	if (!note_popup_up()) {
		return std::nullopt;
	}
	return static_cast<uint8_t>(g_note_popup.type);
}

bind::NoteEdits& note_edits() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteEdits host;
	return host;
}

void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) {
	note_edits().change_notes(notes, change);
}

void change_row(project::RowAddress row, project::RowParamChange change) {
	(void)turn_row(row, row_change_here(change));
}

ShownVelocity shown_velocity(ShownVelocity shown, uint8_t velocity) {
	if (!shown.has_value()) {
		return ShownVelocity{velocity};
	}
	const auto* seen = std::get_if<uint8_t>(&*shown);
	return seen != nullptr && *seen == velocity ? shown : ShownVelocity{MixedVelocities{}};
}

void show_velocity(ShownVelocity shown, int32_t change) {
	if (!shown.has_value()) {
		return;
	}
	const auto* velocity = std::get_if<uint8_t>(&*shown);
	if (velocity == nullptr) {
		// several notes of other velocities: no one value to show, only which way they went
		show_note_popup(change >= 0 ? deluge::l10n::String::STRING_FOR_VELOCITY_INCREASED
		                            : deluge::l10n::String::STRING_FOR_VELOCITY_DECREASED,
		                PopupType::GENERAL);
		return;
	}
	// the automation view's velocity editor draws the value itself
	if (!automation_current()) {
		std::array<char, 22> buffer{};
		(void)snprintf(buffer.data(), buffer.size(), "Velocity: %d", static_cast<int>(*velocity));
		show_note_popup(std::string_view{buffer.data()}, PopupType::GENERAL);
	}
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

std::optional<project::NoteParam> probability_or_iterance_turn(int32_t offset) {
	const bool probability_up = note_popup_of(PopupType::PROBABILITY);
	const bool iterance_up = note_popup_of(PopupType::ITERANCE);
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
