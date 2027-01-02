/// @file
/// @brief The host's `ClipEdits`: the clip-screen edits a scene asks for. The scale-mode and root-note setup, the scale
///        edits, the instrument buttons' acquisition and the drum creator go through the one legacy function that makes
///        each, so the scene and the legacy clip screens share it. A quantize turn applies `QuantizeRow` to each row it
///        reaches and answers the rows it changed; the screen's transpose moves the screen's notes with `MoveNotes`. A
///        kit's rows are resolved from their addresses and written through their Edits (`model/edits/kit_row_edits.h`);
///        the clip view's kit-row gestures call these, so each has this one body. The clip screen's redraw a gesture
///        asks for is the clip root's (`redraw_clip_grid`).

#include "ports/clip_edits.h"
#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/scale_mode.h"
#include "model/drum/drum.h"
#include "model/edits/change_scale.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/move_notes.h"
#include "model/edits/quantize_row.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_clip_colour.h"
#include "model/edits/set_clip_scale_mode.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "ports/audition_voices.h"
#include "ports/board.h"
#include "ports/clip_lookup.h"
#include "ports/clip_output.h"
#include "ports/clip_screen.h"
#include "ports/drum_creator.h"
#include "ports/drum_selection.h"
#include "ports/error_code.h"
#include "ports/instrument_clip_view.h"
#include "ports/knob_focus.h"
#include "ports/load_browser_opens.h"
#include "ports/ports.h"
#include "ports/scale_commands.h"
#include "ports/undo_navigation.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/doc_drum.h"
#include "project/drum_type.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "storage/load/preset_load_session.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "util/synth_noise.h"

import std.compat;
import deluge.music.core;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;

namespace deluge::ports {

namespace {

namespace bind = deluge::ui::scenes::bind;

InstrumentClip* instrument_clip_at(project::ClipAddress address) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(found) : nullptr;
}

/// @return Whether @p address names the current clip and it is an instrument clip: the clip the clip screen's own
///         scale commands act on.
[[nodiscard]] bool current_instrument_clip(project::ClipAddress address) {
	const ::Clip* current = current_clip_at(address);
	return current != nullptr && current->type == ClipType::INSTRUMENT;
}

/// @return The current clip when @p address names it and it is a kit's; else null. The kit rows' gestures edit the
///         clip the clip views show.
[[nodiscard]] InstrumentClip* current_kit_clip(project::ClipAddress address) {
	::Clip* clip = current_clip_at(address);
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
		return nullptr;
	}
	auto* ic = static_cast<InstrumentClip*>(clip);
	return ic->output != nullptr && ic->output->type == OutputType::KIT ? ic : nullptr;
}

/// @return The clip @p row is on.
[[nodiscard]] project::ClipAddress clip_of(project::NoteRowAddress row) {
	return {.clip_id = std::to_underlying(row.clip)};
}

/// @return The row @p row names on the current kit clip; none for another clip's row or a row that is gone.
[[nodiscard]] std::optional<deluge::bridge::RowTarget> current_kit_row(project::NoteRowAddress row) {
	return current_kit_clip(clip_of(row)) != nullptr ? deluge::bridge::row_target(*currentSong, row) : std::nullopt;
}

/// @return Whether @p clip has at least @p count rows, found by stepping its rows rather than by their count, whose
///         container divides by a row's size.
[[nodiscard]] bool has_rows(const InstrumentClip& clip, int32_t count) {
	int32_t seen = 0;
	for (auto it = clip.noteRows.begin(); it != clip.noteRows.end() && seen < count; ++it) {
		seen++;
	}
	return seen >= count;
}

/// @return The kit row @p drum is; none for no drum, or one with no id.
[[nodiscard]] std::optional<project::KitRowId> kit_row_of(const Drum* drum) {
	return drum != nullptr && drum->id() ? std::optional{project::KitRowId{*drum->id()}} : std::nullopt;
}

/// @brief @p edit applied in no undo step.
/// @return The edit's error, with nothing changed; or Error::NONE.
Error apply_unrecorded(deluge::edits::ReversibleEdit& edit) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	return deluge::edits::apply(ctx, edit, nullptr);
}

/// @brief Where a note sits on its row, all a quantize turn moves.
struct NotePlace {
	int32_t pos;
	int32_t length;
	bool operator==(const NotePlace&) const = default;
};

/// @brief Where a clip's notes sit, row after row, to tell afterwards which rows a turn changed. Flat, so that no
///        container's element size calls for a division.
class NotePlaces {
public:
	/// @param clip The clip, whose rows the turn neither adds nor removes.
	explicit NotePlaces(const InstrumentClip& clip) {
		for (const NoteRow& row : clip.noteRows) {
			for (const Note& note : row.notes()) {
				places_.push_back({.pos = note.pos, .length = note.length});
			}
			row_ends_.push_back(static_cast<uint32_t>(std::ssize(places_)));
		}
	}

	/// @return The rows of @p clip whose notes no longer sit where they did.
	[[nodiscard]] std::vector<project::NoteRowAddress> changed_rows(const InstrumentClip& clip) const {
		std::vector<project::NoteRowAddress> changed;
		uint32_t start = 0;
		auto end = row_ends_.begin();
		for (const NoteRow& row : clip.noteRows) {
			if (end == row_ends_.end()) {
				break;
			}
			const std::span<const NotePlace> was{places_.begin() + start, places_.begin() + *end};
			start = *end++;
			if (!same_places(row, was)) {
				if (const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(clip, row)) {
					changed.push_back(*address);
				}
			}
		}
		return changed;
	}

private:
	/// @return Whether @p row's notes sit at @p places, in order.
	[[nodiscard]] static bool same_places(const NoteRow& row, std::span<const NotePlace> places) {
		auto place = places.begin();
		for (const Note& note : row.notes()) {
			if (place == places.end() || *place++ != NotePlace{.pos = note.pos, .length = note.length}) {
				return false;
			}
		}
		return place == places.end();
	}

	std::vector<NotePlace> places_;
	std::vector<uint32_t> row_ends_; ///< each row's end in places_
};

/// @return The rows of @p clip, a quantize turn's: @p rows (none: every row) that hold notes.
[[nodiscard]] std::vector<project::NoteRowAddress>
rows_with_notes(InstrumentClip& clip, std::optional<std::span<const project::NoteRowAddress>> rows) {
	std::vector<project::NoteRowAddress> reached;
	if (rows) {
		for (const project::NoteRowAddress& row : *rows) {
			if (const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*currentSong, row);
			    target && target->clip == &clip && !target->row->hasNoNotes()) {
				reached.push_back(row);
			}
		}
		return reached;
	}
	for (NoteRow& row : clip.noteRows) {
		if (row.hasNoNotes()) {
			continue;
		}
		if (const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(clip, row)) {
			reached.push_back(*address);
		}
	}
	return reached;
}

/// One kit-row gesture's Edits on a clip, recorded as one undo step (`KIT_ROW_EDIT`): the first opens it, the rest
/// record into it. At the gesture's end the step records the clip's rows' scroll as the gesture leaves it, which a
/// redo restores.
class KitRowStep {
public:
	/// @param clip The clip the gesture edits and scrolls.
	explicit KitRowStep(project::ClipAddress clip) : clip_(clip) {}
	KitRowStep(const KitRowStep&) = delete;
	KitRowStep& operator=(const KitRowStep&) = delete;
	~KitRowStep() {
		if (InstrumentClip* clip = instrument_clip_at(clip_); step_ != nullptr && clip != nullptr) {
			::deluge::gui::ui::note_clip_y_scroll_after(*step_, *clip);
		}
	}

	/// @brief Applies @p edit as the gesture's next part. No step opens outside a root view: the gesture is then not
	///        undoable.
	/// @return The edit's error, with nothing changed; or Error::NONE.
	Error apply(deluge::edits::ReversibleEdit& edit) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		if (opened_) {
			return deluge::edits::apply(ctx, edit, step_);
		}
		const Error error = deluge::edits::apply(
		    ctx, edit, deluge::edits::StepOpening{ActionType::KIT_ROW_EDIT, ActionAddition::NOT_ALLOWED}, &step_);
		opened_ = error == Error::NONE;
		return error;
	}
	/// @brief Applies @p edit, a temporary, as the gesture's next part.
	/// @return The edit's error, with nothing changed; or Error::NONE.
	template <std::derived_from<deluge::edits::ReversibleEdit> E>
	Error apply(E&& edit) {
		return apply(static_cast<deluge::edits::ReversibleEdit&>(edit));
	}

private:
	project::ClipAddress clip_;
	Action* step_{nullptr};
	bool opened_{false};
};

class HostClipEdits final : public bind::ClipEdits {
public:
	bind::ScaleOutcome enter_scale_mode(project::ClipAddress clip, bind::ScaleEntry entry) override {
		if (entry.presentation == bind::ScalePresentation::ClipScreen) {
			if (!current_instrument_clip(clip)) {
				return {};
			}
			InstrumentClip& ic = *getCurrentInstrumentClip();
			if (scale_commands::refused(ic)) {
				return {.ran = true, .refused = true};
			}
			ic.yScroll = scale_commands::enter(ic, *currentSong, entry.pad_row);
			scale_commands::entered();
			return {.ran = true, .key = true};
		}
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return {};
		}
		// The keyboard keeps its own pad row: a root it names is pinned at the middle row.
		ic->yScroll = entry.root_note
		                  ? model::enter_scale_mode(*ic, *currentSong, *entry.root_note, kDisplayHeight / 2)
		                  : model::enter_scale_mode(*ic, *currentSong, scale_commands::default_root(), std::nullopt);
		return {.ran = true};
	}

	bool exit_scale_mode(project::ClipAddress clip, bind::ScalePresentation presentation) override {
		if (presentation == bind::ScalePresentation::ClipScreen) {
			if (!current_instrument_clip(clip)) {
				return false;
			}
			(void)scale_commands::exit(*getCurrentInstrumentClip(), *currentSong);
			return true;
		}
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return false;
		}
		(void)edits::leave_scale_mode(*currentSong, *ic);
		return true;
	}

	bool hold_scale_button(project::ClipAddress clip) override {
		if (!current_instrument_clip(clip)) {
			return false;
		}
		scale_commands::hold_root();
		return true;
	}

	bind::ScaleOutcome root_from_row(project::ClipAddress clip, uint8_t y) override {
		if (!current_instrument_clip(clip)) {
			return {};
		}
		if (deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)) {
			auditions().cancel_all(current_audition_clip());
		}
		scale_commands::root_from_row(*getCurrentInstrumentClip(), *currentSong, y);
		return {.ran = true, .key = true};
	}

	bind::ScaleOutcome learn_user_scale(project::ClipAddress clip) override {
		if (!current_instrument_clip(clip)) {
			return {};
		}
		InstrumentClip& ic = *getCurrentInstrumentClip();
		bind::ScaleOutcome out{.ran = true, .user = true};
		if (!ic.in_scale_mode()) {
			out.refused = scale_commands::refused(ic);
			if (!out.refused) {
				ic.yScroll = scale_commands::enter(ic, *currentSong, std::nullopt);
				scale_commands::entered();
				out.key = true;
			}
		}
		scale_commands::learn(*currentSong);
		return out;
	}

	bool change_root_note(project::ClipAddress clip, int8_t root) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return false;
		}
		(void)model::change_root_note(*ic, *currentSong, root, kDisplayHeight / 2);
		return true;
	}

	bool cycle_scale() override {
		return currentSong != nullptr
		       && deluge::edits::change_scale(*currentSong, deluge::edits::scale::CycleScale{}) == Error::NONE;
	}

	bool set_scale(deluge::music::ScaleChoice scale) override { return deluge::ports::scale_commands::select(scale); }

	bool change_device(project::ClipAddress clip, project::TrackKind kind) override {
		if (instrument_clip_at(clip) == nullptr) {
			return false;
		}
		const auto change = [&](OutputType type) {
			// SHIFT makes a new instrument rather than changing the clip's, an FM synth with main's MOD7 held too (the
			// seventh mod button, the board's Mod6). Either completes when the preset acquirer lands it.
			const bool fm = type == OutputType::SYNTH && deluge::ports::board::held(deluge::ui::shell::ButtonId::Mod6);
			if (fm || deluge::ports::board::shift()) {
				(void)deluge::ports::begin_new_instrument(type, fm,
				                                          deluge::storage::PresetConsumer::KeyboardNewInstrument);
				return false;
			}
			return deluge::ports::change_output_type(type, deluge::storage::PresetConsumer::KeyboardChangeType);
		};
		switch (kind) {
		case project::TrackKind::KIT:
			return change(OutputType::KIT);
		case project::TrackKind::SYNTH:
			return change(OutputType::SYNTH);
		case project::TrackKind::MIDI_OUT:
			return deluge::ports::change_output_type(OutputType::MIDI_OUT);
		case project::TrackKind::CV:
			return deluge::ports::change_output_type(OutputType::CV);
		case project::TrackKind::AUDIO:
			return false;
		}
		return false;
	}

	std::vector<project::NoteRowAddress> quantize(project::ClipAddress clip,
	                                              std::optional<std::span<const project::NoteRowAddress>> rows,
	                                              int8_t amount, uint32_t square_ticks) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return {};
		}
		const std::vector<project::NoteRowAddress> reached = rows_with_notes(*ic, rows);
		const NotePlaces before{*ic};

		deluge::edits::Context ctx{*currentSong, currentSong->project};
		// A further turn of the gesture starts from its oldest notes: a row this turn no longer reaches goes back
		if (const Action* open = actionLogger.firstAction[BEFORE];
		    open != nullptr && open->type == ActionType::NOTE_NUDGE && open->openForAdditions) {
			deluge::edits::restore_runs_except(ctx, *open, reached);
		}
		const auto seed = static_cast<uint32_t>(deluge::synth_noise.next()); // one per turn, shared by its rows
		for (const project::NoteRowAddress& row : reached) {
			deluge::edits::QuantizeRow edit{row, static_cast<int32_t>(square_ticks), amount, seed};
			(void)deluge::edits::apply(
			    ctx, edit,
			    deluge::edits::StepOpening{.type = ActionType::NOTE_NUDGE, .addition = ActionAddition::ALLOWED});
		}
		// A turn that moves no note still files its step, empty, which BACK then takes, as main does: its rows' pairs
		// hold nothing, so the step their Edits opened is dropped, and this files it again
		(void)actionLogger.getNewAction(ActionType::NOTE_NUDGE, ActionAddition::ALLOWED);

		if (playbackHandler.isEitherClockActive() && ic->isActiveOnOutput()) {
			deluge::playback::MoveSection section{"deluge::ports::quantize"};
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, ic);
			ic->expectEvent();
			ic->reGetParameterAutomation(stack);
		}

		return before.changed_rows(*ic);
	}

	bool transpose_screen(project::ClipAddress clip, int32_t start, int32_t end, int8_t offset,
	                      bool in_octave) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr || ic->output == nullptr || ic->output->type == OutputType::KIT) {
			return false;
		}
		if (offset == 0) {
			return false; // nothing moves
		}
		const auto on_screen = [&](const Note& note) { return note.pos >= start && note.pos < end; };
		const deluge::music::Key& key = currentSong->project.scale.key;
		const deluge::music::Direction direction =
		    offset > 0 ? deluge::music::Direction::Up : deluge::music::Direction::Down;
		const deluge::music::Wrap wrap = in_octave ? deluge::music::Wrap::Octave : deluge::music::Wrap::None;
		// An accidental keeps its place beside the in-scale row it shows on, rather than snapping into the scale
		const auto destination = [&](int32_t pitch) {
			const int32_t anchor = ic->getDisplayAnchorYNote(pitch, currentSong);
			const int32_t stepped = ic->in_scale_mode() ? key.step_in_key(anchor, direction, wrap)
			                                            : key.step_chromatic(anchor, direction, wrap);
			return stepped + (pitch - anchor);
		};
		// All or nothing, so the intervals between the moved notes stay: refused before anything moves when one row
		// with a note on the screen would leave the range. Rows wrapping within the octave move either way whatever
		// the offset, so each is asked about the way it goes.
		for (NoteRow& row : ic->noteRows) {
			const int32_t pitch = row.y();
			const int32_t to = destination(pitch);
			if (to != pitch && std::ranges::any_of(row.notes(), on_screen)
			    && !ic->isScrollWithinRange(to - pitch, to)) {
				return false;
			}
		}
		std::vector<deluge::edits::NoteMove> moves;
		for (NoteRow& row : ic->noteRows) {
			const int32_t pitch = row.y();
			const int32_t to = destination(pitch);
			const std::optional<project::NoteRowAddress> from = deluge::bridge::address_of(*ic, row);
			if (to == pitch || !from) {
				continue;
			}
			for (const Note& note : row.notes()) {
				if (on_screen(note)) {
					moves.push_back({.from = *from,
					                 .pos = note.pos,
					                 .to = project::PitchRow{.clip = from->clip, .pitch = static_cast<int16_t>(to)}});
				}
			}
		}
		if (moves.empty()) {
			return false;
		}
		deluge::edits::MoveNotes edit{clip, std::move(moves)};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		return deluge::edits::apply(
		           ctx, edit,
		           deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED})
		       == Error::NONE;
	}

	std::expected<bool, bind::ErrorCode> add_kit_row(project::ClipAddress clip) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr || ic->output == nullptr || ic->output->type != OutputType::KIT) {
			return false;
		}
		auto* kit = static_cast<Kit*>(ic->output);
		if (kit->selected_drum() == nullptr) {
			return false;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, ic);
		ModelStackWithNoteRow* row =
		    kit->selected_drum()->lane()
		        ? deluge::bridge::drum_stack_on(*stack, *kit, ic, *kit->selected_drum()->lane())
		        : nullptr;
		if (row == nullptr) {
			return false;
		}
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*ic, *row->getNoteRow());
		if (!address.has_value()) {
			return false;
		}
		const Error error = enter_drum_creator(*address, false);
		if (error != Error::NONE && error != Error::NO_ERROR_BUT_GET_OUT) {
			return std::unexpected(error_code(error));
		}
		return error == Error::NONE;
	}

	void set_affect_entire(project::ClipAddress clip, bool on) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return;
		}
		ic->affectEntire = on;
		deluge::ports::focus_knobs_on(ic);
	}

	void toggle_wrap_editing(project::ClipAddress clip, std::optional<project::RowAddress> row) override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return;
		}
		if (ic->wrapEditing) {
			ic->wrapEditing = false;
			return;
		}
		ic->wrapEditLevel = currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
		const auto* address = row.has_value() ? std::get_if<project::NoteRowAddress>(&*row) : nullptr;
		const std::optional<deluge::bridge::RowTarget> target =
		    address != nullptr ? deluge::bridge::row_target(*currentSong, *address) : std::nullopt;
		const auto level = static_cast<int32_t>(ic->wrapEditLevel);
		ic->wrapEditing = level < ic->loopLength() || (target && level < deluge::bridge::loop_length_of(*target));
	}

	void set_on_automation(project::ClipAddress clip, bool on) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->onAutomationClipView = on;
		}
	}

	void set_on_keyboard(project::ClipAddress clip, bool on) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->onKeyboardScreen = on;
		}
	}

	void shift_colour(project::ClipAddress clip, int32_t offset) override {
		if (instrument_clip_at(clip) != nullptr && currentSong != nullptr) {
			// A run of nudges of one clip's colour is one step
			edits::SetClipColour edit{clip, offset};
			(void)setting_applied(edit, setting_run(std::pair{clip, std::string{"colourOffset"}}));
		}
	}

	void set_keyboard_state(project::ClipAddress clip, const project::KeyboardState& state) override {
		if (InstrumentClip* ic = instrument_clip_at(clip); ic != nullptr) {
			ic->keyboardState = state;
		}
	}

	std::expected<bool, bind::ErrorCode> create_drum(project::NoteRowAddress row, project::DrumType type) override {
		const std::optional<deluge::bridge::RowTarget> target = current_kit_row(row);
		if (!target.has_value()) {
			return false;
		}
		auto& kit = static_cast<Kit&>(*target->clip->output);
		const Drum* playing = target->row->drum;
		if (type != DrumType::SOUND && (!kit.id() || (playing != nullptr && playing->type == type))) {
			return false;
		}
		if (type == DrumType::SOUND) {
			return open_sound_drum_browser(kit, *target->clip, *target->row);
		}
		KitRowStep step{clip_of(row)};
		return give_new_drum(step, kit, row, type).transform([] { return true; });
	}

	std::expected<std::optional<project::NoteRowAddress>, bind::ErrorCode>
	create_drum_row(project::ClipAddress clip, bind::KitRowEnd end, project::DrumType type) override {
		InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr) {
			return std::nullopt;
		}
		auto& kit = static_cast<Kit&>(*ic->output);
		if (type != DrumType::SOUND && !kit.id()) {
			return std::nullopt;
		}
		// A new row at an end of the clip's rows (the Edit holds the place within them)
		const bool lowest = end == bind::KitRowEnd::Lowest;
		const auto new_row = [&](std::optional<project::KitRowId> plays) {
			return deluge::edits::AddNoteRow{
			    project::ClipId{ic->id()}, lowest ? 0 : std::numeric_limits<int32_t>::max(), plays, std::nullopt,
			    lowest ? std::optional{static_cast<int16_t>(ic->colourOffset() - 1)} : std::nullopt};
		};
		// Its address once applied, the rows scrolled up one under a new lowest row
		const auto placed =
		    [&](Error error,
			    const deluge::edits::AddNoteRow& add) -> std::expected<project::NoteRowAddress, bind::ErrorCode> {
			if (error != Error::NONE || !add.id()) {
				return std::unexpected(error_code(Error::INSUFFICIENT_RAM));
			}
			if (lowest) {
				ic->yScroll++;
			}
			return project::NoteRowAddress{.clip = project::ClipId{ic->id()}, .row = *add.id()};
		};

		if (type == DrumType::SOUND) {
			// The row is the browser visit's first edit, in its step: it plays the kit's first drum no row plays, which
			// the browser loads over, and a cancel takes it away again
			deluge::storage::load::presetLoadSession.open_visit();
			deluge::edits::AddNoteRow add = new_row(kit_row_of(kit.getFirstUnassignedDrum(ic)));
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			const std::expected<project::NoteRowAddress, bind::ErrorCode> made =
			    placed(deluge::edits::apply(ctx, add, deluge::storage::load::presetLoadSession.visit_step()), add);
			if (!made.has_value()) {
				deluge::storage::load::presetLoadSession.commit(); // nothing landed: the history as it was
				return std::unexpected(made.error());
			}
			NoteRow* const row = deluge::bridge::row_at(*currentSong, *made);
			if (row == nullptr || !open_sound_drum_browser(kit, *ic, *row)) {
				deluge::storage::load::presetLoadSession.revert(); // no browser to choose in: the visit takes its row
				return std::unexpected(error_code(Error::UNSPECIFIED));
			}
			return *made;
		}
		KitRowStep step{clip};
		deluge::edits::AddNoteRow add = new_row(std::nullopt);
		const std::expected<project::NoteRowAddress, bind::ErrorCode> made = placed(step.apply(add), add);
		if (!made.has_value()) {
			return std::unexpected(made.error());
		}
		return give_new_drum(step, kit, *made, type).transform([&] { return std::optional{*made}; });
	}

	bool delete_kit_row(project::NoteRowAddress row) override {
		const std::optional<deluge::bridge::RowTarget> target = current_kit_row(row);
		if (!target.has_value() || !has_rows(*target->clip, 2)) {
			return false;
		}
		InstrumentClip& clip = *target->clip;
		const int32_t index = target->index;
		const int32_t y = index - clip.yScroll;
		if (clip.isActiveOnOutput() && target->row->drum != nullptr) {
			const AudioExcludedSection section; // the render plays the drum: its voices end with it held
			target->row->drum->drumWontBeRenderedForAWhile();
		}
		// One undo step; the drum stays in the kit (a save prunes it)
		KitRowStep step{clip_of(row)};
		if (step.apply(deluge::edits::RemoveNoteRow{row.clip, row.row}) != Error::NONE) {
			return false;
		}
		// The rows that stay keep their places on screen: the half the row was in closes the gap
		constexpr int32_t kHalfHeight = kDisplayHeight >> 1;
		const bool half_full = has_rows(clip, kHalfHeight);
		if (y < kHalfHeight ? (index == 0 || half_full) : (index == 0 && !half_full)) {
			clip.yScroll--;
		}
		select_drum(nullptr, true);
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		redraw_clip_grid();
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		return true;
	}

	bind::RowSweep delete_unused_kit_rows(project::ClipAddress clip) override {
		InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr) {
			return bind::RowSweep::NotAKit;
		}
		if (!ic->containsAnyNotes()) {
			return bind::RowSweep::NoNotes;
		}
		// One undo step, from the highest row down, keeping one row
		KitRowStep step{clip};
		// From the highest row down, each removal leaving the rows below it where they are; a row goes while another
		// stays: one below it, or one above it kept
		bool kept_above = false;
		NoteRow* last = ic->noteRows.tryGetLast();
		NoteRow* const lowest = last != nullptr ? &*ic->noteRows.begin() : nullptr;
		for (NoteRow* row = last; row != nullptr;) {
			NoteRow* const below = row != lowest ? row - 1 : nullptr;
			const bool goes =
			    row->hasNoNotes() && (below != nullptr || kept_above) && row->row_id()
			    && step.apply(deluge::edits::RemoveNoteRow{project::ClipId{ic->id()}, *row->row_id()}) == Error::NONE;
			kept_above = kept_above || !goes;
			row = below;
		}
		ic->yScroll = 0;
		select_drum(nullptr, true);
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		redraw_clip_grid();
		return bind::RowSweep::Deleted;
	}

	bool move_kit_row(project::NoteRowAddress row, int32_t rows) override {
		const std::optional<deluge::bridge::RowTarget> target = current_kit_row(row);
		if (!target.has_value()) {
			return false;
		}
		InstrumentClip& clip = *target->clip;
		const int32_t from = target->index;
		const int32_t to = rows >= 0 ? from + 1 : from - 1;
		if (rows >= 0 ? target->row == clip.noteRows.tryGetLast() : from == 0) {
			return false; // the end row has no neighbour that way
		}
		KitRowStep step{clip_of(row)};
		if (step.apply(deluge::edits::MoveNoteRow{row.clip, row.row, to}) != Error::NONE) {
			return false;
		}
		// A kit row has no pitch: it must not keep one for the clip's leaving the kit
		clip.noteRows[to].setY(-32768);
		// A stopped kit's arpeggiators are reset so the notes are reassigned; playing, the render does it
		if (!playbackHandler.isEitherClockActive()) {
			const AudioExcludedSection section; // the render steps the arpeggiators, stopped or not
			for (const int32_t i : {from, to}) {
				if (Drum* drum = clip.noteRows[i].drum; drum != nullptr) {
					drum->arpeggiator.reset();
				}
			}
			static_cast<Kit&>(*clip.output).arpeggiator.reset();
		}
		clip.yScroll += rows;
		return true;
	}

	bool reorder_kit_row(project::NoteRowAddress row, project::NoteRowAddress onto) override {
		const std::optional<deluge::bridge::RowTarget> target = current_kit_row(row);
		const std::optional<deluge::bridge::RowTarget> place = current_kit_row(onto);
		if (!target.has_value() || !place.has_value()) {
			return false;
		}
		KitRowStep step{clip_of(row)};
		if (step.apply(deluge::edits::MoveNoteRow{row.clip, row.row, place->index}) != Error::NONE) {
			return false;
		}
		reselect_shown_row();
		return true;
	}

	std::expected<std::optional<project::KitRowId>, bind::ErrorCode> flip_drum(project::NoteRowAddress row,
	                                                                           int8_t offset) override {
		const std::optional<deluge::bridge::RowTarget> target = current_kit_row(row);
		if (!target.has_value()) {
			return std::nullopt;
		}
		NoteRow& played = *target->row;
		Drum* old_drum = played.drum;
		Drum* new_drum = next_unused_drum(static_cast<Kit&>(*target->clip->output), *target->clip, old_drum, offset);
		if (old_drum != nullptr) {
			const AudioExcludedSection section; // the render plays the drum: its voices end with it held
			old_drum->drumWontBeRenderedForAWhile();
		}
		if (new_drum != old_drum) {
			KitRowStep step{clip_of(row)};
			if (step.apply(deluge::edits::SetNoteRowKitRow{row.clip, row.row, kit_row_of(new_drum)}) != Error::NONE) {
				return std::unexpected(error_code(Error::BUG));
			}
		}
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		select_drum(played.drum, true);
		return kit_row_of(played.drum);
	}

	void remove_drum(project::ClipAddress clip, project::KitRowId drum) override {
		InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr) {
			return;
		}
		auto& kit = static_cast<Kit&>(*ic->output);
		Drum* removed = kit.drumWithId(std::to_underlying(drum));
		if (!kit.id() || removed == nullptr) {
			return;
		}
		// Each applied in no step, which lets go of the drum at once
		int32_t index = 0;
		if (NoteRow* row = ic->getNoteRowForDrum(removed, &index); row != nullptr && row->row_id()) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ic->player().stop_row(*deluge::bridge::row_stack_of(memory, *currentSong, *ic, *row), *row);
			const project::NoteRowId row_id = *row->row_id();
			deluge::edits::SetNoteRowKitRow relink{project::ClipId{ic->id()}, row_id,
			                                       kit_row_of(kit.getFirstUnassignedDrum(ic))};
			(void)apply_unrecorded(relink);
			if (row->drum == nullptr && row->hasNoNotes() && ic->getNumNoteRows() > 1) {
				if (index == 0) {
					ic->yScroll--;
				}
				deluge::edits::RemoveNoteRow remove_row{project::ClipId{ic->id()}, row_id};
				(void)apply_unrecorded(remove_row);
			}
		}
		deluge::edits::RemoveKitRow remove_kit_row{project::TrackId{*kit.id()}, drum};
		(void)apply_unrecorded(remove_kit_row);
	}

private:
	/// @brief Give @p row, on @p kit's clip, a new drum of @p type (MIDI or gate) as @p step's next parts: a kit row of
	///        that type and the row playing it; the drum selected.
	/// @return The error when it could not be made; what was done stays in the step.
	static std::expected<void, bind::ErrorCode> give_new_drum(KitRowStep& step, Kit& kit, project::NoteRowAddress row,
	                                                          project::DrumType type) {
		deluge::edits::AddKitRow add{
		    project::TrackId{*kit.id()}, std::numeric_limits<int32_t>::max(),
		    project::DocDrum::with_identity(
		        {.drum_type = type, .channel = static_cast<uint8_t>(type == DrumType::GATE ? 2 : 0)})};
		Drum* made = nullptr;
		if (step.apply(add) == Error::NONE && add.id().has_value()
		    && step.apply(deluge::edits::SetNoteRowKitRow{row.clip, row.row, add.id()}) == Error::NONE) {
			made = kit.drumWithId(std::to_underlying(*add.id()));
		}
		if (made == nullptr) {
			return std::unexpected(error_code(Error::INSUFFICIENT_RAM));
		}
		select_drum(made, true);
		return {};
	}

	/// @brief The synth preset browser opened to load a sound into @p row of @p kit's @p clip: over its sound drum, or
	///        a new one.
	/// @return Whether the browser opened.
	static bool open_sound_drum_browser(Kit& kit, InstrumentClip& clip, NoteRow& row) {
		auto* drum =
		    row.drum != nullptr && row.drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(row.drum) : nullptr;
		return deluge::gui::ui::openSynthToKitRowBrowser(kit, clip, drum, row);
	}
};

/// @brief Where the free functions below send their calls: the host's, or a spec's recording fake. Only the UI tier
///        reads it, so it sits in SDRAM.
PLACE_SDRAM_BSS constinit bind::ClipEdits* routed = nullptr;

[[nodiscard]] bind::ClipEdits& edits() {
	return routed != nullptr ? *routed : clip_edits();
}

} // namespace

bind::ClipEdits& clip_edits() {
	static constinit HostClipEdits host;
	return host;
}

void route_clip_edits(bind::ClipEdits* to) {
	routed = to;
}

std::vector<project::NoteRowAddress> quantize(project::ClipAddress clip,
                                              std::optional<std::span<const project::NoteRowAddress>> rows,
                                              int8_t amount, uint32_t square_ticks) {
	return edits().quantize(clip, rows, amount, square_ticks);
}

bool transpose_screen(project::ClipAddress clip, int32_t start, int32_t end, int8_t offset, bool in_octave) {
	return edits().transpose_screen(clip, start, end, offset, in_octave);
}

std::expected<bool, bind::ErrorCode> create_drum(project::NoteRowAddress row, project::DrumType type) {
	return edits().create_drum(row, type);
}

std::expected<std::optional<project::NoteRowAddress>, bind::ErrorCode>
create_drum_row(project::ClipAddress clip, bind::KitRowEnd end, project::DrumType type) {
	return edits().create_drum_row(clip, end, type);
}

bool delete_kit_row(project::NoteRowAddress row) {
	return edits().delete_kit_row(row);
}

bind::RowSweep delete_unused_kit_rows(project::ClipAddress clip) {
	return edits().delete_unused_kit_rows(clip);
}

bool move_kit_row(project::NoteRowAddress row, int32_t rows) {
	return edits().move_kit_row(row, rows);
}

bool reorder_kit_row(project::NoteRowAddress row, project::NoteRowAddress onto) {
	return edits().reorder_kit_row(row, onto);
}

std::expected<std::optional<project::KitRowId>, bind::ErrorCode> flip_drum(project::NoteRowAddress row, int8_t offset) {
	return edits().flip_drum(row, offset);
}

void remove_drum(project::ClipAddress clip, project::KitRowId drum) {
	edits().remove_drum(clip, drum);
}

::Drum* next_unused_drum(::Kit& kit, ::InstrumentClip& clip, ::Drum* from, int8_t offset) {
	// The kit's drums in its rows' order, then no drum, round again; a drum the kit does not hold is followed by none
	const auto next = [&](::Drum* drum) -> ::Drum* {
		if (drum == nullptr) {
			return kit.drum_at(0);
		}
		const std::optional<int32_t> at = kit.index_of(drum);
		return at.has_value() ? kit.drum_at(*at + 1) : nullptr;
	};
	const auto unused = [&](::Drum* drum) { return drum == nullptr || clip.getNoteRowForDrum(drum) == nullptr; };
	// Once round the cycle, and once more for a start outside it
	const int64_t bound = std::ranges::distance(kit.drums()) + 2;
	if (offset >= 0) {
		::Drum* drum = from;
		for (int64_t i = 0; i < bound; ++i) {
			drum = next(drum);
			if (drum == from || unused(drum)) {
				return drum;
			}
		}
		return from;
	}
	// Backwards: the last unused one before the cycle comes back to the start
	::Drum* found = from;
	::Drum* drum = next(from);
	for (int64_t i = 0; i < bound && drum != from; ++i, drum = next(drum)) {
		if (unused(drum)) {
			found = drum;
		}
	}
	return found;
}

} // namespace deluge::ports
