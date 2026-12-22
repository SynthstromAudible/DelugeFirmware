/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/ui/shell_host/drum_creator.h"
#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/shell_host/error_code.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/take_visit.h"

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/sample_visit.h"
#include "gui/ui/shell_drum_creator.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/version_visit.h"
#include "model/instrument/create_drum.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "storage/load/randomize_drums.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/drum_creator.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "util/menu_entry.h"

#include "base/error.h"
#include "board_layout.hpp"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
import std.compat;

namespace deluge::gui::shell_host {
namespace {

/// Where a take's row and drum land: the take's visit, opened for them; none when it could not be opened (they then
/// file no undo step).
std::optional<edits::Landing> take_landing() {
	(void)ui::open_take_visit();
	if (edits::VersionVisit* take = ui::take_visit(); take != nullptr) {
		return edits::Landing{take};
	}
	return std::nullopt;
}

namespace bind = deluge::ui::scenes::bind;

/// @return The current clip when @p address names it and it plays a kit; else null.
[[nodiscard]] ::InstrumentClip* current_kit_clip(project::ClipAddress address) {
	::Clip* clip = current_clip_at(address);
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
		return nullptr;
	}
	auto* ic = static_cast<::InstrumentClip*>(clip);
	return ic->output != nullptr && ic->output->type == OutputType::KIT ? ic : nullptr;
}

/// @return The current clip when @p address names it and it plays a synth; else null.
[[nodiscard]] ::InstrumentClip* current_synth_clip(project::ClipAddress address) {
	::Clip* clip = current_clip_at(address);
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
		return nullptr;
	}
	auto* ic = static_cast<::InstrumentClip*>(clip);
	return ic->output != nullptr && ic->output->type == OutputType::SYNTH ? ic : nullptr;
}

/// @return @p clip's kit's drum @p id is; null for none.
[[nodiscard]] ::Drum* drum_of(::InstrumentClip& clip, std::optional<project::KitRowId> id) {
	return id.has_value() ? static_cast<::Kit&>(*clip.output).drumWithId(std::to_underlying(*id)) : nullptr;
}

/// @return The kit row @p drum is; none for no drum, or one with no id.
[[nodiscard]] std::optional<project::KitRowId> kit_row_of(const ::Drum* drum) {
	return drum != nullptr && drum->id() ? std::optional{project::KitRowId{*drum->id()}} : std::nullopt;
}

/// @return Whether RECORD may open the drum recorder: no audio is recorded and no take records.
[[nodiscard]] bool may_record() {
	return AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE
	       && playbackHandler.recording == RecordingMode::OFF;
}

/// @return Whether a count-in is running, during which the creator's buttons do nothing.
[[nodiscard]] bool counting_in() {
	return playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn != 0u;
}

/// @brief A synth's auditions ended and its first oscillator's file selector opened, the menu's one site that names a
///        node rather than a root.
/// @return Whether the menu opened; false, with nothing done, during a count-in.
bool open_synth_file(::InstrumentClip& clip) {
	if (counting_in()) {
		return false;
	}
	if (gui::ui::ui_mode_held(UI_MODE_AUDITIONING)) {
		auditions().cancel_all(current_audition_clip());
	}
	return deluge::gui::ui::openMenu(&clip, /*sourceIndex=*/0, /*performanceView=*/false,
	                                 /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
	                                 /*kitGlobalFx=*/false, deluge::gui::ui::MenuNode::Osc0FileSelector);
}

/// @return What opening the creator's guest came to: the creator closes, with the error it ran into, if any (none for
///         a row on no current kit clip).
std::expected<bool, bind::ErrorCode> opened(Error e) {
	if (e == Error::NONE || e == Error::NO_ERROR_BUT_GET_OUT) {
		return true;
	}
	return std::unexpected(error_code(e));
}

class HostDrumCreator final : public bind::DrumCreator {
public:
	[[nodiscard]] bool may_open() const override { return gui::ui::clip_view_current(); }

	[[nodiscard]] std::optional<project::KitRowId>
	next_unused_drum(project::ClipAddress clip, std::optional<project::KitRowId> from, int8_t offset) const override {
		::InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr) {
			return std::nullopt;
		}
		return kit_row_of(
		    shell_host::next_unused_drum(static_cast<::Kit&>(*ic->output), *ic, drum_of(*ic, from), offset));
	}

	[[nodiscard]] bind::DrumShown drum(project::ClipAddress clip, std::optional<project::KitRowId> id) const override {
		::InstrumentClip* ic = current_kit_clip(clip);
		::Drum* drum = ic != nullptr ? drum_of(*ic, id) : nullptr;
		return drum != nullptr ? drum_shown(*drum) : bind::DrumShown{.name = "NONE"};
	}

	void release(project::ClipAddress clip, int16_t y, std::optional<project::KitRowId> id) override {
		::InstrumentClip* ic = current_kit_clip(clip);
		::Drum* drum = ic != nullptr ? drum_of(*ic, id) : nullptr;
		const std::optional<project::NoteRowAddress> empty =
		    drum != nullptr ? shell_host::empty_kit_row(y) : std::nullopt;
		::NoteRow* row = empty.has_value() ? bridge::row_at(*currentSong, *empty) : nullptr;
		if (row != nullptr) {
			bridge::set_row_drum(*currentSong, *ic, *row, drum);
			AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		}
	}

	std::expected<bind::DrumMade, bind::ErrorCode> create_drum(project::ClipAddress clip, int16_t y,
	                                                           project::DrumType type) override {
		::InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr || counting_in() || (type != DrumType::SOUND && !ic->output->id())) {
			return bind::DrumMade{.closes = false, .shown = std::nullopt};
		}
		std::optional<project::NoteRowAddress> given;
		gui::ui::set_ui_mode(UI_MODE_AUDITIONING);
		// The row with no drum the pad shows, or a new one at that end of the rows
		const ::NoteRow* shown = ic->getNoteRowOnScreen(y, currentSong);
		const std::optional<project::NoteRowAddress> empty =
		    shown != nullptr && shown->drum == nullptr ? bridge::address_of(*ic, *shown) : std::nullopt;
		if (empty.has_value()) {
			const std::expected<bool, bind::ErrorCode> made = shell_host::create_drum(*empty, type);
			if (!made.has_value()) {
				return std::unexpected(made.error());
			}
			if (!*made) {
				return bind::DrumMade{.closes = true, .shown = std::nullopt};
			}
			given = empty;
		}
		else {
			const bind::KitRowEnd end = y < -ic->yScroll ? bind::KitRowEnd::Lowest : bind::KitRowEnd::Highest;
			const std::expected<std::optional<project::NoteRowAddress>, bind::ErrorCode> made =
			    shell_host::create_drum_row({.clip_id = ic->id()}, end, type);
			if (!made.has_value()) {
				return std::unexpected(made.error());
			}
			if (!made->has_value()) {
				return bind::DrumMade{.closes = true, .shown = std::nullopt};
			}
			given = *made;
			reselect_shown_row(); // a new lowest row moves every row up
		}
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		select_shown_row(static_cast<uint8_t>(y));
		if (y < kDisplayHeight) {
			resume_shown_row(static_cast<uint8_t>(y));
		}
		return bind::DrumMade{.closes = true, .shown = type != DrumType::SOUND ? drum_at(*given) : std::nullopt};
	}

	/// @return The drum @p row plays, as the creator names it; none for no row or no drum.
	[[nodiscard]] static std::optional<bind::DrumShown> drum_at(project::NoteRowAddress row) {
		const ::NoteRow* played = bridge::row_at(*currentSong, row);
		if (played == nullptr || played->drum == nullptr) {
			return std::nullopt;
		}
		return drum_shown(*played->drum);
	}

	std::expected<std::optional<bind::DrumShown>, bind::ErrorCode> replace_drum(project::ClipAddress clip,
	                                                                            project::DrumType type) override {
		::InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr || counting_in() || (type != DrumType::SOUND && !ic->output->id())) {
			return std::nullopt;
		}
		auditions().cut_to_one(current_audition_clip());
		// The held audition's row: none when an undo has taken it away under the audition
		const std::optional<project::RowAddress> selected = ui::note_edit::selected_row();
		const auto* address = selected.has_value() ? std::get_if<project::NoteRowAddress>(&*selected) : nullptr;
		::NoteRow* row = address != nullptr ? bridge::row_at(*currentSong, *address) : nullptr;
		const std::optional<uint8_t> y = ui::note_edit::selected_y();
		if (row == nullptr || !y.has_value()) {
			return std::nullopt;
		}
		if (row->drum != nullptr) {
			if (type != DrumType::SOUND && row->drum->type == type) {
				return std::nullopt; // already that kind of drum
			}
			row->drum->drumWontBeRenderedForAWhile();
		}
		ui::note_edit::audition_release(*y);
		auditions().reassess(current_audition_clip(), *y);
		const std::expected<bool, bind::ErrorCode> made = shell_host::create_drum(*address, type);
		if (!made.has_value()) {
			return std::unexpected(made.error());
		}
		if (!*made) {
			return std::nullopt;
		}
		resume_shown_row(*y);
		return type != DrumType::SOUND ? drum_at(*address) : std::nullopt;
	}

	std::expected<bool, bind::ErrorCode> open(project::ClipAddress clip, int16_t y, bool record, bool quiet) override {
		::InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr || (record && (counting_in() || !may_record()))) {
			return false;
		}
		// The browser's new row is the sample visit's first edit, in its step; a take's, the take visit's
		const bool visit = !record && ui::open_sample_visit(ActionType::KIT_ROW_EDIT);
		const int32_t rows_before = std::ssize(ic->noteRows);
		const std::optional<project::NoteRowAddress> row = shell_host::empty_kit_row(
		    y, record ? take_landing() : std::optional<edits::Landing>{ui::sample_visit_step()});
		if (!row.has_value()) {
			if (visit) {
				(void)ui::close_sample_visit(ui::SampleVisitEnd::Dropped);
			}
			if (record) {
				ui::close_take_visit(ui::TakeVisitEnd::NotKept);
			}
			return std::unexpected(error_code(Error::INSUFFICIENT_RAM));
		}
		instrumentClipSetFileBrowserShouldNotPreview(quiet);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		return opened(shell_host::enter_drum_creator(*row, record, std::ssize(ic->noteRows) > rows_before));
	}

	std::expected<bool, bind::ErrorCode> open_on_audition(project::ClipAddress clip, bool record) override {
		if (!record) {
			if (::InstrumentClip* synth = current_synth_clip(clip); synth != nullptr) {
				return open_synth_file(*synth);
			}
		}
		::InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr || counting_in() || (record && !may_record())) {
			return false;
		}
		auditions().cut_to_one(current_audition_clip());
		const std::optional<uint8_t> y = ui::note_edit::selected_y();
		::NoteRow* row = y.has_value() ? ic->getNoteRowOnScreen(*y, currentSong) : nullptr;
		if (row == nullptr) {
			return false;
		}
		// The recorder silences the drum before the auditions end, the browser after
		if (record && row->drum != nullptr) {
			row->drum->drumWontBeRenderedForAWhile();
		}
		if (gui::ui::ui_mode_held(UI_MODE_AUDITIONING)) {
			auditions().cancel_all(current_audition_clip());
		}
		if (!record && row->drum != nullptr) {
			row->drum->drumWontBeRenderedForAWhile();
		}
		if (const std::optional<project::NoteRowAddress> address = bridge::address_of(*ic, *row)) {
			return opened(shell_host::enter_drum_creator(*address, record));
		}
		return true;
	}

	[[nodiscard]] bool loading() const override {
		return gui::ui::ui_mode_held(UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES);
	}

	bool randomize(project::ClipAddress clip) override {
		if (current_kit_clip(clip) == nullptr || gui::ui::ui_mode_is(UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES)) {
			return false;
		}
		return randomize_drum_samples() == ActionResult::DEALT_WITH;
	}

	void delete_row(project::NoteRowAddress row, uint8_t y) override {
		close_edit_presses_if_none();
		auditions().reassess(current_audition_clip(), y);
		if (!delete_kit_row(row)) {
			return;
		}
		gui::ui::set_ui_mode(UI_MODE_NONE);
	}

	void hold_mode(bind::KitRowMode mode, bool held) override {
		if (mode == bind::KitRowMode::DraggingRow) {
			gui::ui::publish_ui_mode(UI_MODE_DRAGGING_KIT_NOTEROW, held);
		}
		else if (held) {
			gui::ui::set_ui_mode(UI_MODE_ADDING_DRUM_NOTEROW);
		}
		else if (gui::ui::ui_mode_is(UI_MODE_ADDING_DRUM_NOTEROW)) {
			gui::ui::set_ui_mode(UI_MODE_NONE);
		}
	}

	std::expected<std::optional<uint8_t>, bind::ErrorCode> flip_auditioned(project::ClipAddress clip,
	                                                                       int8_t offset) override {
		::InstrumentClip* ic = current_kit_clip(clip);
		if (ic == nullptr || counting_in()) {
			return std::nullopt;
		}
		auditions().cut_to_one(current_audition_clip());
		const std::optional<project::RowAddress> selected = ui::note_edit::selected_row();
		const auto* address = selected.has_value() ? std::get_if<project::NoteRowAddress>(&*selected) : nullptr;
		const std::optional<uint8_t> y = ui::note_edit::selected_y();
		const std::optional<bridge::RowTarget> target =
		    address != nullptr ? bridge::row_target(*currentSong, *address) : std::nullopt;
		if (!target.has_value() || !y.has_value()) {
			return std::nullopt;
		}
		if (playbackHandler.isEitherClockActive()) {
			bridge::stop_row_note(*currentSong, *target->clip, *target->row);
		}
		ui::note_edit::audition_release(*y);
		auditions().reassess(current_audition_clip(), *y);
		const std::expected<std::optional<project::KitRowId>, bind::ErrorCode> flipped =
		    shell_host::flip_drum(*address, static_cast<int8_t>(std::clamp<int32_t>(offset, -1, 1)));
		// The audition taken up again on the drum the row now plays
		resume_shown_row(*y);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		if (!flipped.has_value()) {
			return std::unexpected(flipped.error());
		}
		return y;
	}
};

} // namespace

Error enter_drum_creator(project::NoteRowAddress address, bool record, bool row_is_new) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(*currentSong, address);
	::InstrumentClip* ic = target.has_value() ? current_kit_clip({.clip_id = target->clip->id()}) : nullptr;
	if (ic == nullptr) {
		if (record) {
			ui::close_take_visit(ui::TakeVisitEnd::NotKept); // no take: the visit its row opened goes
		}
		return Error::NO_ERROR_BUT_GET_OUT;
	}
	// Back with no file undoes the visit when that leaves no trace: the row it made goes, or the row's drum comes back
	const bool undo_on_back = row_is_new || target->row->drum != nullptr;
	// The browser's drum is the sample visit's; a take's, the take visit's, which the recorder closes
	if (!record) {
		(void)ui::open_sample_visit(ActionType::KIT_ROW_EDIT);
	}
	const Error made =
	    model::create_drum(*currentSong, *ic, *target->row, record,
		                   record ? take_landing() : std::optional<edits::Landing>{ui::sample_visit_step()});
	if (made != Error::NONE) {
		if (!record) {
			(void)ui::close_sample_visit(ui::SampleVisitEnd::Dropped);
		}
		else {
			ui::close_take_visit(ui::TakeVisitEnd::NotKept);
		}
		return made;
	}
	auto* drum = static_cast<::SoundDrum*>(target->row->drum);
	select_drum(drum);
	// The creator edits the new drum, not the kit's FX a grid gesture under AFFECT ENTIRE may have left it on
	ui::clearMenuKitGlobalFx();
	// The ported browser, or for a take the ported recorder, on the new drum (`gui/ui/shell_drum_creator.h`)
	if (!(record ? ui::openShellDrumRecorder(ic) : ui::openShellDrumCreator(ic, drum, undo_on_back))) {
		if (!record) {
			(void)ui::close_sample_visit(ui::SampleVisitEnd::Chosen); // the drum stays, an ordinary empty one
		}
		else {
			ui::close_take_visit(ui::TakeVisitEnd::NotKept); // no take: its row and drum go
		}
		return Error::UNSPECIFIED;
	}
	return Error::NONE;
}

std::optional<project::NoteRowAddress> empty_kit_row(int32_t y, const std::optional<deluge::edits::Landing>& step) {
	::InstrumentClip* ic = getCurrentInstrumentClip();
	if (ic == nullptr || ic->output == nullptr || ic->output->type != OutputType::KIT) {
		return std::nullopt;
	}
	// A row with no drum at y first: older songs may hold one
	::NoteRow* row = ic->getNoteRowOnScreen(y, currentSong);
	if (row == nullptr || row->drum != nullptr) {
		row = nullptr;
		const bool lowest = y < -ic->yScroll;
		if (step) {
			// It plays the kit's first drum no row plays, as a row made outside a step does
			const Drum* unplayed = static_cast<::Kit*>(ic->output)->getFirstUnassignedDrum(ic);
			deluge::edits::AddNoteRow add{
			    project::ClipId{ic->id()}, lowest ? 0 : std::numeric_limits<int32_t>::max(),
			    unplayed != nullptr && unplayed->id() ? std::optional{project::KitRowId{*unplayed->id()}}
				                                      : std::nullopt,
			    std::nullopt, lowest ? std::optional{static_cast<int16_t>(ic->colourOffset() - 1)} : std::nullopt};
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			if (deluge::edits::apply(ctx, add, *step) == Error::NONE && add.id()) {
				if (lowest) {
					ic->yScroll++;
				}
				row = bridge::row_at(*currentSong, {.clip = project::ClipId{ic->id()}, .row = *add.id()});
			}
		}
		else {
			bridge::with_clip_stack(*currentSong, *ic,
			                        [&](auto* clip_stack) { row = ic->createNewNoteRowForKit(clip_stack, lowest); });
		}
		reselect_shown_row(); // a new lowest row moves every row up
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
	return row != nullptr ? bridge::address_of(*ic, *row) : std::nullopt;
}

bind::DrumCreator& drum_creator() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostDrumCreator host;
	return host;
}

} // namespace deluge::gui::shell_host
