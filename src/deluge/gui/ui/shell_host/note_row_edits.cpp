/// @file
/// @brief The host's NoteRowEdits: each held-audition row edit resolved from the row's address and written through its
///        Edit. Both clip views' encoder arms call these, so each edit has this one body.
///
/// The clip screen's own facts a gesture shows itself through stay the screen's: the pad row a row is drawn on, where
/// its squares fall and its horizontal scroll (`views::clip_timeline`, whose scroll animates as the encoder's other
/// scrolls do), the selection redrawn after a row is made, and the rows' scroll with the held auditions following.

#include "gui/ui/shell_host/shell_host.h"

#include "base/divide.h"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/timeline_view.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/repeat_note_edit.h"
#include "model/edits/set_euclidean_events.h"
#include "model/edits/set_note_row_length.h"
#include "model/edits/shift_note_row.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "storage/flash_storage.h"
#include "util/c_string.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <variant>

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief How long after the horizontal encoder's release a length turn is still taken for the rotation that came
///        before it: a turn after it sets the length.
constexpr uint32_t kRowLengthAfterRotateMs = 250;

/// @return The current instrument clip's id, or none when the current clip is not an instrument clip.
[[nodiscard]] std::optional<project::ClipId> current_clip_id() {
	const ::InstrumentClip* clip = currentSong != nullptr ? getCurrentInstrumentClip() : nullptr;
	return clip != nullptr ? std::optional{project::ClipId{clip->id()}} : std::nullopt;
}

/// @brief The row @p row names on the current clip, a melodic pitch's made first when @p create asks (as a press on
///        the pitch makes it).
/// @return The row; none for another clip's row, a row that is gone, a kit's pitch, a pitch with no row and no
///         @p create, or a row refused.
[[nodiscard]] std::optional<deluge::bridge::RowTarget> row_for_edit(const project::RowAddress& row, bool create) {
	const std::optional<project::ClipId> current = current_clip_id();
	if (!current.has_value()) {
		return std::nullopt;
	}
	std::optional<project::NoteRowAddress> address;
	if (const auto* named = std::get_if<project::NoteRowAddress>(&row)) {
		address = named->clip == *current ? std::optional{*named} : std::nullopt;
	}
	else {
		const auto& pitch = std::get<project::PitchRow>(row);
		::InstrumentClip* clip = getCurrentInstrumentClip();
		if (pitch.clip != *current || clip->output->type == OutputType::KIT) {
			return std::nullopt; // a kit's pad rows are its drums'
		}
		if (const ::NoteRow* existing = clip->getNoteRowForYNote(pitch.pitch); existing != nullptr) {
			address = deluge::bridge::address_of(*clip, *existing);
		}
		else if (create) {
			address = create_note_row(pitch);
		}
	}
	return address.has_value() ? deluge::bridge::row_target(*currentSong, *address) : std::nullopt;
}

/// @return Ticks from square @p square's start to the next square's, held within @p effective_length, at the clip
///         screen's zoom and scroll.
[[nodiscard]] int32_t square_width(const TimelineView& timeline, int32_t square, int32_t effective_length) {
	return std::min(effective_length, timeline.getPosFromSquare(square + 1)) - timeline.getPosFromSquare(square);
}

/// @return How many squares of @p width cover @p length ticks, the last one partly.
[[nodiscard]] int32_t squares_covering(int32_t length, int32_t width) {
	return static_cast<int32_t>(deluge::base::trunc_div(length - 1, width)) + 1;
}

/// @brief Pad row @p y redrawn on @p ui, when it is on the screen.
void render_row(UI* ui, int32_t y) {
	if (y >= 0 && y < kDisplayHeight) {
		uiNeedsRendering(ui, 1u << y, 0);
	}
}

/// @brief @p label and @p number as a temporary popup.
void popup_number(const char* label, int32_t number) {
	char buffer[24];
	std::strcpy(buffer, label);
	intToString(number, buffer + std::strlen(buffer));
	display->popupTextTemporary(buffer);
}

/// @brief Whether the automation view is the current UI and takes the note edits (its note editor or its params).
[[nodiscard]] bool automation_current() {
	const std::optional<note_edit::Surface> owner = note_edit::owner();
	return getCurrentUI() == getRootUI()
	       && (owner == note_edit::Surface::AUTOMATION_NOTES || owner == note_edit::Surface::AUTOMATION_PARAMS);
}

/// @brief @p row's playback resumed from its new length while a clock runs and its clip is active, as a length change
///        resumes it.
void resume_row(::InstrumentClip& clip, ::NoteRow& row, ModelStackWithNoteRow* stack) {
	if (playbackHandler.isEitherClockActive() && currentSong->isClipActive(&clip)) {
		row.resumePlayback(stack, true);
	}
}

/// @brief @p target's length by @p offset squares, the screen scrolled to the row's end first; @p y is the pad row it
///        is drawn on.
void turn_length(const deluge::bridge::RowTarget& target, int32_t offset, int32_t y) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *currentSong, *target.clip, *target.row);
	if (stack == nullptr) {
		return;
	}
	TimelineView& timeline = views::clip_timeline();
	const int32_t old_length = stack->getLoopLength();
	// A screen that does not show the row's end scrolls there first, and that is the turn
	if (timeline.scrollRightToEndOfLengthIfNecessary(old_length)) {
		return;
	}
	const int32_t width = square_width(timeline, 0, kMaxSequenceLength);
	const int32_t new_steps = squares_covering(old_length, width) + offset;
	if (new_steps <= 0) {
		return;
	}
	const int32_t new_length = new_steps * width;
	if (new_length > kMaxSequenceLength) {
		return;
	}

	edits::Context ctx{*currentSong, currentSong->project};
	// Read before the run's revert below can move them
	const std::pair<int32_t, bool> played{stack->getLastProcessedPos(), target.row->hasIndependentPlayPos()};
	// Lengthening into what this run of turns trimmed: the run is undone first, chopped notes and automation back
	const bool resumed = edits::resume_trimmed_run(ctx, target.address, new_length);
	const int32_t own_length = target.row->loopLengthIfIndependent();
	if (resumed && (own_length == new_length || (own_length == 0 && target.clip->loopLength() == new_length))) {
		resume_row(*target.clip, *target.row, stack); // the revert reached the length
	}
	else {
		edits::SetNoteRowLength edit{target.address, new_length, played};
		const Error error = edits::apply(ctx, edit,
		                                 edits::StepOpening{.type = ActionType::NOTEROW_LENGTH_EDIT,
		                                                    .addition = ActionAddition::ALLOWED,
		                                                    .join_same_scope_only = true});
		if (error != Error::NONE) {
			display->displayError(error);
			if (resumed) {
				resume_row(*target.clip, *target.row, stack);
			}
			return;
		}
	}

	// The screen follows the row's end: right when it grew past the screen, else left when the screen is past it
	const bool scrolled = (offset > 0 && timeline.scrollRightToEndOfLengthIfNecessary(new_length))
	                      || timeline.scrollLeftIfTooFarRight(new_length);
	popup_number("Steps: ", new_steps);
	target.clip->expectEvent();
	if (!scrolled) {
		render_row(getCurrentUI(), y);
	}
}

/// @brief @p target's notes rotated by @p offset squares, or with no row only the direction shown; @p y is the pad row
///        it is drawn on.
void turn_rotation(const std::optional<deluge::bridge::RowTarget>& target, int32_t offset, int32_t y) {
	if (target.has_value()) {
		const int32_t width = square_width(views::clip_timeline(), 0, kMaxSequenceLength);
		// The automation view's note editor rotates the notes and MPE, its params their automation; the clip view
		// rotates the notes and MPE, and the automation too unless the device keeps that to the automation view
		const bool in_automation = automation_current();
		const bool in_note_editor = note_edit::root_surface() == note_edit::Surface::AUTOMATION_NOTES;
		const bool rotate_automation = in_automation ? !in_note_editor : !FlashStorage::automationShift;
		const bool rotate_notes = !in_automation || in_note_editor;
		edits::Context ctx{*currentSong, currentSong->project};
		edits::ShiftNoteRow edit{target->address, offset * width, rotate_automation, rotate_notes};
		const Error error = edits::apply(ctx, edit,
		                                 edits::StepOpening{.type = ActionType::NOTEROW_HORIZONTAL_SHIFT,
		                                                    .addition = ActionAddition::ALLOWED,
		                                                    .join_same_scope_only = true});
		if (error != Error::NONE) {
			display->displayError(error);
			return;
		}
		render_row(getCurrentUI(), y);
	}
	display->popupTextTemporary(offset > 0 ? "Rotated right" : "Rotated left");
}

/// @brief @p target's Euclidean events by @p offset (0, or no row, shows the count); @p y is the pad row it is drawn
///        on.
void turn_euclidean(const std::optional<deluge::bridge::RowTarget>& target, int32_t offset, int32_t y) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack =
	    target.has_value() ? deluge::bridge::row_stack_of(memory, *currentSong, *target->clip, *target->row) : nullptr;
	// No row is a pitch's, whose length would be the clip's
	const int32_t length = stack != nullptr ? stack->getLoopLength() : getCurrentInstrumentClip()->loopLength();
	const int32_t width = square_width(views::clip_timeline(), 0, kMaxSequenceLength);
	const int32_t available = squares_covering(length, width);

	int32_t count = 0;
	if (stack == nullptr) {
		if (offset != 0) {
			return;
		}
	}
	else {
		const auto old_count = static_cast<int32_t>(std::ssize(target->row->notes));
		count = old_count + offset;
		// Below none, or above what the row has room for on a turn up, the count stays; a turn down from above the
		// room comes down to it
		if (count < 0 || (count > available && offset >= 0)) {
			count = old_count;
		}
		else if (count > available) {
			count = available;
		}
		if (offset != 0 && count != old_count) {
			edits::Context ctx{*currentSong, currentSong->project};
			// The run's turns sum the real change in count: a held turn changes less than its offset
			edits::SetEuclideanEvents edit{target->address, count - old_count,           count, available,
			                               length,          static_cast<uint32_t>(width)};
			const Error error = edits::apply(ctx, edit,
			                                 edits::StepOpening{.type = ActionType::EUCLIDEAN_NUM_EVENTS_EDIT,
			                                                    .addition = ActionAddition::ALLOWED,
			                                                    .join_same_scope_only = true});
			if (error != Error::NONE) {
				display->displayError(error);
				return;
			}
		}
	}

	char buffer[34];
	std::strcpy(buffer, "Events: ");
	intToString(count, buffer + std::strlen(buffer));
	std::strcat(buffer, " of ");
	intToString(available, buffer + std::strlen(buffer));
	display->popupTextTemporary(buffer);
	// the automation view's note editor and the menu's note-row editor show this row too
	render_row(getRootUI(), y);
}

class HostNoteRowEdits final : public bind::NoteRowEdits {
public:
	void change_length(project::RowAddress row, int32_t offset) override {
		// A turn soon after a rotation's release is taken for that rotation; later, it sets the length
		if (note_edit::turns_blocked(note_edit::Axis::HORIZONTAL)) {
			if (!note_edit::horizontal_quiet_for(kRowLengthAfterRotateMs)) {
				return;
			}
			note_edit::unblock_turns(note_edit::Axis::HORIZONTAL);
		}
		if (const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/true)) {
			turn_length(*target, offset, views::clip_row_display_y(row).value_or(-1));
		}
		note_edit::mark_row_edited();
	}

	void rotate(project::RowAddress row, int32_t offset) override {
		const std::optional<int32_t> y = views::clip_row_display_y(row);
		if (!y.has_value()) {
			return; // a row the current clip does not hold
		}
		turn_rotation(row_for_edit(row, /*create=*/false), offset, *y);
		// a turn after the encoder's release is not a length turn
		note_edit::block_turns(note_edit::Axis::HORIZONTAL);
		note_edit::mark_row_edited();
	}

	void change_euclidean_events(project::RowAddress row, int32_t offset) override {
		// a press of the vertical encoder shows the count; a turn changes it
		if (offset == 0) {
			if (const std::optional<int32_t> y = views::clip_row_display_y(row)) {
				turn_euclidean(row_for_edit(row, /*create=*/false), 0, *y);
			}
			return;
		}
		if (const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/true)) {
			turn_euclidean(target, offset, views::clip_row_display_y(row).value_or(-1));
		}
		note_edit::block_turns(note_edit::Axis::VERTICAL);
		note_edit::mark_row_edited();
	}

	void change_note_repeat(project::RowAddress row, int32_t offset) override {
		// The repeats are the one held note's; a single press held on another row is not this row's note.
		std::optional<uint8_t> slot;
		std::optional<note_edit::Press> press;
		for (uint8_t s = 0; s < note_edit::kSlots && !press.has_value(); s++) {
			press = note_edit::at(s);
			slot = s;
		}
		if (note_edit::count() == 1 && press.has_value() && project::RowAddress{press->row} != row) {
			return;
		}
		note_edit::block_turns(note_edit::Axis::VERTICAL);
		if (note_edit::count() != 1 || !press.has_value()) {
			return; // one press at a time
		}
		const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*currentSong, press->row);
		if (!target.has_value() || current_clip_id() != std::optional{press->row.clip}) {
			return;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *currentSong, *target->clip, *target->row);
		if (stack == nullptr) {
			return;
		}

		const TimelineView& timeline = views::clip_timeline();
		const int32_t square_start = timeline.getPosFromSquare(press->x);
		const int32_t width = square_width(timeline, press->x, stack->getLoopLength());
		int32_t search[2]{square_start, square_start + width};
		int32_t found[2];
		target->row->notes.searchDual(search, found);
		const int32_t old_count = found[1] - found[0];
		int32_t count = old_count + offset;

		// Showing only, or a count the square cannot hold: the count as it is
		if (offset == 0 || count < 1 || count > width) {
			count = old_count;
		}
		else {
			press->blurred = true; // the square now holds several notes
			note_edit::update(*slot, *press);
			edits::Context ctx{*currentSong, currentSong->project};
			edits::RepeatNoteEdit edit{target->address, offset, square_start,
			                           width,           count,  target->clip->getWrapEditLevel()};
			const Error error = edits::apply(ctx, edit,
			                                 edits::StepOpening{.type = ActionType::NOTE_REPEAT_EDIT,
			                                                    .addition = ActionAddition::ALLOWED,
			                                                    .join_same_scope_only = true});
			if (error != Error::NONE) {
				display->displayError(error);
				return;
			}
			// the automation view's note editor shows the notes too
			uiNeedsRendering(getCurrentUI(), 0xFFFFFFFF, 0);
			target->clip->expectEvent();
		}
		popup_number("Note repeats: ", count);
	}

	std::optional<project::NoteRowAddress> create_row(project::PitchRow at) override {
		if (current_clip_id() != std::optional{at.clip}) {
			return std::nullopt;
		}
		::InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip->output->type == OutputType::KIT) {
			return std::nullopt; // a kit's rows are its drums'
		}
		if (const ::NoteRow* existing = clip->getNoteRowForYNote(at.pitch)) {
			return deluge::bridge::address_of(*clip, *existing);
		}
		// made by pitch: a hidden accidental gets a row of its own, not the in-scale row it is drawn on
		::NoteRow* made = clip->create_note_row_for_pitch(at.pitch);
		if (made == nullptr) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return std::nullopt;
		}
		if (note_edit::selected_row() == project::RowAddress{at}) {
			// the selection named this pitch, which now has a row: name that row, on the pad row the selection shows
			note_edit::select_row(note_edit::selected_y().value_or(0), at.clip, made->row_id(), std::nullopt);
		}
		else {
			views::clip_reselect_display_row(); // the selected pad row's pitch may now have its row
		}
		return deluge::bridge::address_of(*clip, *made);
	}

	void mute_pad(project::RowAddress row) override { instrumentClipView.mute_row(row); }

	void scroll_rows(project::ClipAddress clip, int32_t rows) override {
		// every row edit acts on the instrument clip the view shows
		const ::Clip* current = current_clip_at(clip);
		if (current == nullptr || current->type != ClipType::INSTRUMENT) {
			return;
		}
		(void)views::clip_scroll_rows(rows);
	}
};

} // namespace

bind::NoteRowEdits& note_row_edits() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteRowEdits host;
	return host;
}

void change_note_row_length(project::RowAddress row, int32_t offset) {
	note_row_edits().change_length(row, offset);
}

void rotate_note_row(project::RowAddress row, int32_t offset) {
	note_row_edits().rotate(row, offset);
}

void change_euclidean_events(project::RowAddress row, int32_t offset) {
	note_row_edits().change_euclidean_events(row, offset);
}

void change_note_repeat(project::RowAddress row, int32_t offset) {
	note_row_edits().change_note_repeat(row, offset);
}

std::optional<project::NoteRowAddress> create_note_row(project::PitchRow at) {
	return note_row_edits().create_row(at);
}

void press_row_mute_pad(project::RowAddress row) {
	note_row_edits().mute_pad(row);
}

void scroll_note_rows(project::ClipAddress clip, int32_t rows) {
	note_row_edits().scroll_rows(clip, rows);
}

} // namespace deluge::gui::shell_host
