/// @file
/// @brief The host's NoteRowEdits: each held-audition row edit resolved from the row's address and written through its
///        Edit. Both clip views' encoder arms call these, so each edit has this one body.
///
/// The clip screen's row scroll and its timeline animations stay the clip root's (`instrument_clip_root.h`): a length
/// turn keeps the clip's end on screen as the encoder's other scrolls do, and the rows scroll with the held auditions
/// following.

#include "ui/scenes/bind/ports/note_row_edits.h"
#include "base/error.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/error_code.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "processing/players/clip_player.h"
#include "ui/scenes/bind/ports/error_code.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/repeat_note_edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_mute.h"
#include "model/edits/set_euclidean_events.h"
#include "model/edits/set_note_row_length.h"
#include "model/edits/shift_note_row.h"
#include "model/instrument/audition_holds.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "util/outcome.h"
#include "util/sound_menu_open.h"

#include "base/error.h"
#include "board_layout.hpp"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
import std.compat;
import deluge.base.numeric.divide;
import deluge.base.containers.fixed_vector;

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

/// @return How many notes @p row has: the index past its last, found by the notes' binary search, as the vector's size
///         would divide by a note's size.
[[nodiscard]] int32_t note_count(const ::NoteRow& row) {
	return row.notes().first_at_or_after(std::numeric_limits<int32_t>::max());
}

/// @brief A held run of Euclidean or repeat turns on one row (and for repeats, one square), as its undo step records
///        them. A turn of exactly the opposite size to the last turn the step recorded takes the step's newest turn
///        back instead of recording itself, and taking back its only turn undoes the step; so a run back at its start
///        by turns of other sizes keeps its step.
///
/// The recorded turns are kept as stretches of turns that each changed the count by the same amount, one slot a
/// stretch: a run of any length with at most `kStretches` changes of turn size is taken back exactly. Past that the
/// oldest stretch goes, and the run can no longer be taken back to its start (its step then stays).
class TurnRun {
public:
	/// @brief A turn that takes the newest recorded one back: the count before that one, and whether it was the run's
	///        only one.
	struct Reversal {
		int32_t count;
		bool undoes_step;
	};
	/// @return What a turn of @p offset on @p row at @p square takes back of the run in @p newest (the log's newest
	///         step); none for a turn the step records.
	[[nodiscard]] std::optional<Reversal> reversal(const ::Action* newest, project::NoteRowAddress row, int32_t square,
	                                               int32_t offset) const {
		if (!holds(newest) || row != row_ || square != square_ || offset != -last_offset_ || stretches_.empty()) {
			return std::nullopt;
		}
		const Stretch& newest_stretch = stretches_[stretches_.size() - 1];
		return Reversal{.count = newest_stretch.first + (newest_stretch.turns - 1) * newest_stretch.change,
		                .undoes_step = stretches_.size() == 1 && newest_stretch.turns == 1 && !forgot_oldest_};
	}
	/// @brief A turn that is not a reversal is about to be applied while @p newest is the log's newest step: unless
	/// that
	///        step is the run's own and open, the turn starts a run of its own, whatever step it then joins or makes (a
	///        step that reuses the run's old address and clock would otherwise read as its continuation).
	void restart_unless_holding(const ::Action* newest) {
		if (!holds(newest)) {
			forget();
		}
	}
	/// @brief The newest recorded turn taken back.
	void take_back() {
		Stretch& newest_stretch = stretches_[stretches_.size() - 1];
		if (--newest_stretch.turns == 0) {
			stretches_.pop_back();
		}
	}
	/// @brief A turn of @p offset recorded into @p step, taking the count from @p count_before to @p count_after; a
	///        step other than the run's starts a new run.
	void record(const ::Action* step, project::NoteRowAddress row, int32_t square, int32_t offset, int32_t count_before,
	            int32_t count_after) {
		if (step == nullptr) {
			forget();
			return;
		}
		if (!holds(step) || row != row_ || square != square_) {
			forget();
			step_ = step;
			step_type_ = step->type;
			step_made_ = step->creationTime;
			row_ = row;
			square_ = square;
		}
		last_offset_ = offset;
		const int32_t change = count_after - count_before;
		if (!stretches_.empty()) {
			Stretch& newest_stretch = stretches_[stretches_.size() - 1];
			if (newest_stretch.change == change
			    && newest_stretch.first + newest_stretch.turns * newest_stretch.change == count_before) {
				newest_stretch.turns++;
				return;
			}
		}
		if (stretches_.size() == kStretches) {
			// the oldest stretch goes: the run can no longer be taken back to its start
			for (size_t i = 1; i < kStretches; i++) {
				stretches_[i - 1] = stretches_[i];
			}
			stretches_.pop_back();
			forgot_oldest_ = true;
		}
		(void)stretches_.try_push_back(Stretch{.first = count_before, .change = change, .turns = 1});
	}
	/// @brief No run.
	void forget() {
		step_ = nullptr;
		stretches_.clear();
		forgot_oldest_ = false;
		last_offset_ = 0;
	}

private:
	/// @brief Recorded turns that each changed the count by `change`, the first from `first`.
	struct Stretch {
		int32_t first = 0;
		int32_t change = 0;
		int32_t turns = 0;
	};

	/// @return Whether @p step is the run's own, still open: the same step, not another made since where it was.
	[[nodiscard]] bool holds(const ::Action* step) const {
		return step != nullptr && step == step_ && step->type == step_type_ && step->creationTime == step_made_
		       && step->openForAdditions;
	}

	static constexpr size_t kStretches = 64;
	const ::Action* step_ = nullptr;
	ActionType step_type_{};
	uint32_t step_made_ = 0;
	project::NoteRowAddress row_{};
	int32_t square_ = 0;
	int32_t last_offset_ = 0;
	base::containers::FixedVector<Stretch, kStretches> stretches_{};
	bool forgot_oldest_ = false;
};

/// @brief The log's newest step undone and dropped, with nothing to redo: a run taken back to its start.
void undo_run_step() {
	if (actionLogger.revert(BEFORE, true, false)) {
		actionLogger.deleteLog(AFTER);
	}
}

/// @return How many squares of @p width cover @p length ticks, the last one partly.
[[nodiscard]] int32_t squares_covering(int32_t length, int32_t width) {
	return static_cast<int32_t>(deluge::base::numeric::trunc_div(length - 1, width)) + 1;
}

/// @brief The main pads drawn again, as pad row @p y changed, when it is on the screen.
void render_row(int32_t y) {
	if (y >= 0 && y < kDisplayHeight) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	}
}

/// @return @p error as the scenes say it.
[[nodiscard]] bind::ErrorCode code_of(Error error) {
	return {.code = static_cast<int16_t>(error)};
}

/// @brief @p row's playback resumed from its new length while a clock runs and its clip is active, as a length change
///        resumes it.
void resume_row(::InstrumentClip& clip, ::NoteRow& row, ModelStackWithNoteRow* stack) {
	if (playbackHandler.isEitherClockActive() && currentSong->isClipActive(&clip)) {
		clip.player().resume_row(*stack, row, true);
	}
}

/// @brief Whether the automation view is the root, in its note editor or on its params, whatever lies over it.
[[nodiscard]] bool automation_is_root() {
	const std::optional<note_edit::Surface> root = note_edit::root_surface();
	return root == note_edit::Surface::AUTOMATION_NOTES || root == note_edit::Surface::AUTOMATION_PARAMS;
}

/// @brief Whether the current clip's rows may scroll by @p rows: a kit stays within its rows and one screen past them
///        (and under the note-row editors, on a row: the selected row's drum becomes the one scrolled to), a melodic
///        clip within its pitch range.
bool rows_may_scroll(::InstrumentClip& clip, int32_t rows) {
	if (clip.output->type != OutputType::KIT) {
		const int32_t edge = rows > 0 ? kDisplayHeight - 1 + rows : rows;
		return clip.isScrollWithinRange(rows, clip.getYNoteFromYDisplay(edge, currentSong));
	}
	if (rows >= 0 ? static_cast<int16_t>(clip.yScroll + rows) > static_cast<int16_t>(clip.getNumNoteRows() - 1)
	              : clip.yScroll + rows < 1 - kDisplayHeight) {
		return false;
	}
	// The note-row editors keep the selected pad row on a row
	if (deluge::gui::ui::noteRowEditorOpen() || automation_notes_root()) {
		const int32_t to = note_edit::selected_y().value_or(0) + rows;
		const ::NoteRow* row = clip.getNoteRowOnScreen(to, currentSong);
		if (row == nullptr) {
			return false;
		}
		select_drum(row->drum, true);
	}
	return true;
}

/// @brief The held auditions off before a scroll, a recorded one's note ended.
void auditions_off(bool recording) {
	for (uint8_t y = 0; y < kDisplayHeight; y++) {
		if (!note_edit::row_velocity(y).has_value()) {
			continue;
		}
		audition_voices().silence(current_audition_clip(), y);
		if (recording) {
			audition_voices().record(current_audition_clip(), y, std::nullopt, false);
		}
	}
}

/// @brief After a scroll, each held audition sounded again on the row now under its pad (recorded, a row made for it
///        if need be, when the song records); a kit's pad row with no row lets its audition go. The first still held
///        selects a kit's drum, unless a note-row editor shows it already.
/// @return The pad row of the first held audition, whose note or drum the scroll names; none for none, or under the
///         automation view's note editor.
std::optional<uint8_t> auditions_on(::InstrumentClip& clip, bool recording) {
	const bool kit = clip.output->type == OutputType::KIT;
	const bool in_row_editor = deluge::gui::ui::noteRowEditorOpen();
	const bool in_automation_editor = automation_notes_root();
	std::optional<uint8_t> shown;
	bool any_ended = false;
	for (uint8_t y = 0; y < kDisplayHeight; y++) {
		const std::optional<uint8_t> velocity = note_edit::row_velocity(y);
		if (!velocity.has_value()) {
			continue;
		}
		const ::NoteRow* row = clip.getNoteRowOnScreen(y, currentSong);
		if (kit && row == nullptr) {
			note_edit::audition_release(y);
			note_edit::set_row_velocity(y, std::nullopt);
			any_ended = true;
		}
		else if (kit && row->drum != nullptr && note_edit::row_auditioned(y)) {
			// The drum now under the held pad is the one a choke spares
			deluge::model::live_note::audition_hold(y, *row->drum);
		}
		else if (row == nullptr || !deluge::players::row_sounding(clip, *row)) {
			if (recording) {
				audition_voices().record(current_audition_clip(), y,
				                         static_cast<uint8_t>(static_cast<Instrument*>(clip.output)->defaultVelocity),
				                         false);
			}
			audition_voices().sound(current_audition_clip(), y, *velocity, 0);
		}
		if (shown || !note_edit::row_auditioned(y)) {
			continue;
		}
		if (!in_automation_editor) {
			shown = y;
		}
		if (kit && !in_row_editor && !in_automation_editor) {
			const ::NoteRow* row = clip.getNoteRowOnScreen(y, currentSong);
			select_drum(row != nullptr ? row->drum : nullptr, true);
		}
		if (clip.output->type == OutputType::SYNTH && deluge::gui::ui::rangePickerOpen()) {
			deluge::gui::ui::changeRangeForNote(clip.getYNoteFromYDisplay(y, currentSong)
			                                    + static_cast<SoundInstrument*>(clip.output)->getTranspose());
		}
	}
	if (any_ended) {
		auditions().some_ended(current_audition_clip(), true);
	}
	return shown;
}

/// @brief The current instrument clip's rows scrolled by @p rows, as the vertical encoder scrolls them: the held
///        auditions moved to the rows now under their pads and the held notes riding along, the selection named
///        again from what its pad row shows.
/// @return What the first held audition names on its new row, and the error a held note's ride met.
bind::RowScroll scroll_shown_rows(int32_t rows) {
	::InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr || !rows_may_scroll(*clip, rows)) {
		return {};
	}
	std::optional<uint8_t> shown;
	const bool recording = playbackHandler.shouldRecordNotesNow() && currentSong->isClipActive(clip);
	auditions_off(recording);
	const auto scroll = [&] {
		clip->yScroll += rows;
		reselect_shown_row();
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		shown = auditions_on(*clip, recording);
	};
	// Held notes ride the scroll onto the rows then under their pads; the automation view's rows never move
	std::optional<Error> ride_error;
	if (note_edit::count() > 0 && !automation_is_root()) {
		ride_error = ride_held_notes({.clip_id = clip->id()}, scroll);
	}
	else {
		scroll();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	// Named after the kit's drum is selected for the row.
	return {.shown = shown ? shown_note(*shown) : std::nullopt,
	        .error = ride_error.transform([](Error e) { return error_code(e); })};
}

/// @brief @p target's length by @p offset squares, the screen scrolled to the row's end first; @p y is the pad row it
///        is drawn on.
/// @return The row's steps after it; none for a turn that only scrolled or changed nothing.
bind::RowEditRead<int32_t> turn_length(const deluge::bridge::RowTarget& target, int32_t offset, int32_t y) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *currentSong, *target.clip, *target.row);
	if (stack == nullptr) {
		return std::nullopt;
	}
	const int32_t old_length = stack->getLoopLength();
	// A screen that does not show the row's end scrolls there first, and that is the turn
	if (instrumentClipScrollRightToEnd(old_length)) {
		return std::nullopt;
	}
	const int32_t width = square_width(0, kMaxSequenceLength);
	const int32_t new_steps = squares_covering(old_length, width) + offset;
	if (new_steps <= 0) {
		return std::nullopt;
	}
	const int32_t new_length = new_steps * width;
	if (new_length > kMaxSequenceLength) {
		return std::nullopt;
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
			if (resumed) {
				resume_row(*target.clip, *target.row, stack);
			}
			return std::unexpected{code_of(error)};
		}
	}

	// The screen follows the row's end: right when it grew past the screen, else left when the screen is past it
	const bool scrolled =
	    (offset > 0 && instrumentClipScrollRightToEnd(new_length)) || instrumentClipScrollLeftIfPastEnd(new_length);
	target.clip->expectEvent();
	if (!scrolled) {
		render_row(y);
	}
	return new_steps;
}

/// @brief @p target's notes rotated by @p offset squares, or with no row only the direction shown; @p y is the pad row
///        it is drawn on.
/// @return The offset turned, which way it reads.
bind::RowEditRead<int32_t> turn_rotation(const std::optional<deluge::bridge::RowTarget>& target, int32_t offset,
                                         int32_t y) {
	if (target.has_value()) {
		const int32_t width = square_width(0, kMaxSequenceLength);
		// The automation view's note editor rotates the notes and MPE, its params their automation; the clip view
		// rotates the notes and MPE, and the automation too unless the device keeps that to the automation view
		const bool in_automation = automation_current();
		const bool in_note_editor = in_automation && automation_notes_root();
		const bool rotate_automation = in_automation ? !in_note_editor : !FlashStorage::automationShift;
		const bool rotate_notes = !in_automation || in_note_editor;
		edits::Context ctx{*currentSong, currentSong->project};
		edits::ShiftNoteRow edit{target->address, offset * width, rotate_automation, rotate_notes};
		const Error error = edits::apply(ctx, edit,
		                                 edits::StepOpening{.type = ActionType::NOTEROW_HORIZONTAL_SHIFT,
		                                                    .addition = ActionAddition::ALLOWED,
		                                                    .join_same_scope_only = true});
		if (error != Error::NONE) {
			return std::unexpected{code_of(error)};
		}
		render_row(y);
	}
	return offset;
}

/// @brief @p target's Euclidean events by @p offset (0, or no row, shows the count); @p y is the pad row it is drawn
///        on.
/// @return The events and the row's steps after it; none for a turn with no row.
bind::RowEditRead<bind::EventsTurn> turn_euclidean(TurnRun& run, const std::optional<deluge::bridge::RowTarget>& target,
                                                   int32_t offset, int32_t y) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack =
	    target.has_value() ? deluge::bridge::row_stack_of(memory, *currentSong, *target->clip, *target->row) : nullptr;
	// No row is a pitch's, whose length would be the clip's
	const int32_t length = stack != nullptr ? stack->getLoopLength() : getCurrentInstrumentClip()->loopLength();
	const int32_t width = square_width(0, kMaxSequenceLength);
	const int32_t available = squares_covering(length, width);

	int32_t count = 0;
	if (stack == nullptr) {
		if (offset != 0) {
			return std::nullopt;
		}
	}
	else {
		const int32_t old_count = note_count(*target->row);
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
			const std::optional<TurnRun::Reversal> back =
			    run.reversal(actionLogger.firstAction[BEFORE], target->address, 0, offset);
			if (back.has_value() && back->undoes_step) {
				run.forget();
				undo_run_step();
			}
			else {
				const int32_t to = back.has_value() ? back->count : count;
				if (!back.has_value()) {
					run.restart_unless_holding(actionLogger.firstAction[BEFORE]);
				}
				edits::Context ctx{*currentSong, currentSong->project};
				edits::SetEuclideanEvents edit{target->address, to, available, length, static_cast<uint32_t>(width)};
				::Action* step = nullptr;
				const Error error = edits::apply(ctx, edit,
				                                 edits::StepOpening{.type = ActionType::EUCLIDEAN_NUM_EVENTS_EDIT,
				                                                    .addition = ActionAddition::ALLOWED,
				                                                    .join_same_scope_only = true},
				                                 &step);
				if (error != Error::NONE) {
					return std::unexpected{code_of(error)};
				}
				if (back.has_value()) {
					run.take_back();
				}
				else {
					run.record(step, target->address, 0, offset, old_count, to);
				}
			}
		}
	}

	// the automation view's note editor and the menu's note-row editor show this row too
	render_row(y);
	return bind::EventsTurn{.events = count, .steps = available};
}

class HostNoteRowEdits final : public bind::NoteRowEdits {
public:
	bind::RowEditRead<int32_t> change_length(project::RowAddress row, int32_t offset, uint32_t now_ms) override {
		// A turn soon after a rotation's release is taken for that rotation; later, it sets the length
		if (note_edit::turns_blocked(note_edit::Axis::HORIZONTAL)) {
			if (!note_edit::horizontal_quiet_for(kRowLengthAfterRotateMs, now_ms)) {
				return std::nullopt;
			}
			note_edit::unblock_turns(note_edit::Axis::HORIZONTAL);
		}
		bind::RowEditRead<int32_t> read = std::nullopt;
		if (const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/true)) {
			read = turn_length(*target, offset, row_display_y(row).value_or(-1));
		}
		note_edit::mark_row_edited();
		return read;
	}

	bind::RowEditRead<int32_t> rotate(project::RowAddress row, int32_t offset) override {
		const std::optional<int32_t> y = row_display_y(row);
		if (!y.has_value()) {
			return std::nullopt; // a row the current clip does not hold
		}
		const bind::RowEditRead<int32_t> read = turn_rotation(row_for_edit(row, /*create=*/false), offset, *y);
		// a turn after the encoder's release is not a length turn
		note_edit::block_turns(note_edit::Axis::HORIZONTAL);
		note_edit::mark_row_edited();
		return read;
	}

	bind::RowEditRead<bind::EventsTurn> change_euclidean_events(project::RowAddress row, int32_t offset) override {
		// a press of the vertical encoder reads the count; a turn changes it
		if (offset == 0) {
			if (const std::optional<int32_t> y = row_display_y(row)) {
				return turn_euclidean(euclidean_run_, row_for_edit(row, /*create=*/false), 0, *y);
			}
			return std::nullopt;
		}
		bind::RowEditRead<bind::EventsTurn> read = std::nullopt;
		if (const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/true)) {
			read = turn_euclidean(euclidean_run_, target, offset, row_display_y(row).value_or(-1));
		}
		note_edit::block_turns(note_edit::Axis::VERTICAL);
		note_edit::mark_row_edited();
		return read;
	}

	bind::RowEditRead<int32_t> change_note_repeat(project::RowAddress row, int32_t offset) override {
		// The repeats are the one held note's; a single press held on another row is not this row's note.
		std::optional<uint8_t> slot;
		std::optional<note_edit::Press> press;
		for (uint8_t s = 0; s < note_edit::kSlots && !press.has_value(); s++) {
			press = note_edit::at(s);
			slot = s;
		}
		if (note_edit::count() == 1 && press.has_value() && project::RowAddress{press->row} != row) {
			return std::nullopt;
		}
		note_edit::block_turns(note_edit::Axis::VERTICAL);
		if (note_edit::count() != 1 || !press.has_value()) {
			return std::nullopt; // one press at a time
		}
		const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*currentSong, press->row);
		if (!target.has_value() || current_clip_id() != std::optional{press->row.clip}) {
			return std::nullopt;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *currentSong, *target->clip, *target->row);
		if (stack == nullptr) {
			return std::nullopt;
		}

		const int32_t square_start = song_clip_timeline().pos_from_square(press->x);
		const int32_t width = square_width(press->x, stack->getLoopLength());
		int32_t search[2]{square_start, square_start + width};
		int32_t found[2];
		target->row->notes().search_dual(search, found);
		const int32_t old_count = found[1] - found[0];
		int32_t count = old_count + offset;

		// Showing only, or a count the square cannot hold: the count as it is
		if (offset == 0 || count < 1 || count > width) {
			count = old_count;
		}
		else {
			const std::optional<TurnRun::Reversal> back =
			    repeat_run_.reversal(actionLogger.firstAction[BEFORE], target->address, square_start, offset);
			if (back.has_value() && back->undoes_step) {
				repeat_run_.forget();
				undo_run_step();
			}
			else {
				const int32_t to = back.has_value() ? back->count : count;
				if (!back.has_value()) {
					repeat_run_.restart_unless_holding(actionLogger.firstAction[BEFORE]);
				}
				edits::Context ctx{*currentSong, currentSong->project};
				edits::RepeatNoteEdit edit{{.row = target->address,
				                            .pos = static_cast<uint32_t>(square_start),
				                            .length = static_cast<uint32_t>(width)},
				                           to};
				::Action* step = nullptr;
				const Error error = edits::apply(ctx, edit,
				                                 edits::StepOpening{.type = ActionType::NOTE_REPEAT_EDIT,
				                                                    .addition = ActionAddition::ALLOWED,
				                                                    .join_same_scope_only = true},
				                                 &step);
				if (error != Error::NONE) {
					return std::unexpected{code_of(error)};
				}
				if (back.has_value()) {
					repeat_run_.take_back();
				}
				else {
					repeat_run_.record(step, target->address, square_start, offset, old_count, to);
				}
			}
			if (std::optional<note_edit::Press> pressed = note_edit::at(*slot)) {
				pressed->blurred = true; // the square now holds several notes
				note_edit::update(*slot, *pressed);
			}
			// the automation view's note editor shows the notes too
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			target->clip->expectEvent();
		}
		return count;
	}

	bind::RowEditRead<project::NoteRowAddress> create_row(project::PitchRow at) override {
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
		// made by pitch: a hidden accidental gets a row of its own, not the in-scale row it is drawn on. The row is
		// made directly, as main makes it
		::NoteRow* made = clip->create_note_row_for_pitch(at.pitch);
		if (made == nullptr) {
			return std::unexpected{code_of(Error::INSUFFICIENT_RAM)};
		}
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*clip, *made);
		if (address.has_value()) {
			follow_made_row(at, address->row);
		}
		return address;
	}

	void mute_pad(project::RowAddress row) override {
		// the pad row only repaints, so it is read before a pitch's row is made
		const std::optional<int32_t> y = row_display_y(row);
		::InstrumentClip* clip = currentSong != nullptr ? getCurrentInstrumentClip() : nullptr;
		if (clip == nullptr) {
			return;
		}
		const bool kit = clip->output->type == OutputType::KIT;
		const bool may_select_drum =
		    !isUIModeActive(UI_MODE_STUTTERING) && !automation_notes_root() && !deluge::gui::ui::noteRowEditorOpen();
		// The row is made directly, before the mute's step opens, as main makes it
		if (const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/true);
		    target.has_value() && target->row != nullptr) {
			deluge::edits::toggle_row_mute(*target->clip, *target->row, *currentSong);
			if (may_select_drum && kit) {
				select_drum(target->row->drum);
			}
			// the root's side pads: the automation view may be the one pressed
			if (y.has_value() && *y >= 0 && *y < kDisplayHeight) {
				deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
			}
		}
		// a kit's pad row with no row: the press deselects the drum
		else if (kit && may_select_drum && std::holds_alternative<project::NoteRowAddress>(row)
		         && std::get<project::NoteRowAddress>(row).clip == project::ClipId{clip->id()}) {
			select_drum(nullptr);
		}
	}

	bind::RowScroll scroll_rows(project::ClipAddress clip, int32_t rows) override {
		// every row edit acts on the instrument clip the view shows
		const ::Clip* current = current_clip_at(clip);
		if (current == nullptr || current->type != ClipType::INSTRUMENT) {
			return {};
		}
		return scroll_shown_rows(rows);
	}

	// The scene repaints its own pads; the colour the clip view caches for the row is recalculated with it.
	void shift_colour(project::RowAddress row, int32_t offset) override { (void)shift_row_colour(row, offset); }

private:
	TurnRun euclidean_run_{};
	TurnRun repeat_run_{};
};

} // namespace

std::optional<int32_t> shift_row_colour(project::RowAddress row, int32_t offset) {
	const std::optional<deluge::bridge::RowTarget> target = row_for_edit(row, /*create=*/false);
	if (!target.has_value()) {
		return std::nullopt;
	}
	int32_t colour = target->row->colourOffset() + offset;
	if (colour >= 72) {
		colour -= 72;
	}
	if (colour < 0) {
		colour += 72;
	}
	target->row->setColourOffset(static_cast<int8_t>(colour));
	base::notify::raise(base::notify::Dirty::RowColours);
	return row_display_y(row);
}

int32_t square_width(int32_t square, int32_t effective_length) {
	const deluge::ui::scenes::timeline::TimelineState timeline = song_clip_timeline();
	return std::min(effective_length, timeline.pos_from_square(square + 1)) - timeline.pos_from_square(square);
}

std::optional<deluge::bridge::RowTarget> row_for_edit(const project::RowAddress& row, bool create) {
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

bind::NoteRowEdits& note_row_edits() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteRowEdits host;
	return host;
}

std::optional<project::NoteRowAddress> create_note_row(project::PitchRow at) {
	const bind::RowEditRead<project::NoteRowAddress> made = note_row_edits().create_row(at);
	if (!made.has_value()) {
		// an outcome: whatever is up shows the error, as the scenes' own presses do (`services::made_row`)
		deluge::outcome::raise(
		    deluge::outcome::OutcomeKind::Failed,
		    deluge::base::notify::FailureOutcome{made.error().code, deluge::base::notify::Where::SessionEdit, 0});
		return std::nullopt;
	}
	return *made;
}

void follow_made_row(project::PitchRow at, project::NoteRowId made) {
	if (note_edit::selected_row() == project::RowAddress{at}) {
		// the selection named this pitch, which now has a row: name that row, on the pad row the selection shows
		note_edit::select_row(note_edit::selected_y().value_or(0), at.clip, made, std::nullopt);
	}
	else {
		reselect_shown_row(); // the selected pad row's pitch may now have its row
	}
}

void press_row_mute_pad(project::RowAddress row) {
	note_row_edits().mute_pad(row);
}

void scroll_note_rows(project::ClipAddress clip, int32_t rows) {
	(void)note_row_edits().scroll_rows(clip, rows);
}

} // namespace deluge::gui::shell_host
