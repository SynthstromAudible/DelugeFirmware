#include "ui/scenes/bind/ports/audition_voices.h"
#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/instrument/audition_holds.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/record_events.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/auditions.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"
#include "util/sound_menu_open.h"

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
import std.compat;

import deluge.music.western;

namespace deluge::gui::shell_host {

namespace {

/// @brief The note readout the clip views show a held value in (`services/note_readout.h`).
[[nodiscard]] deluge::ui::scenes::services::NoteReadout& readout() {
	return deluge::gui::ui::shared_note_edit_session().readout();
}

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief The instrument clip @p clip names in the current song, or null.
::InstrumentClip* clip_of(project::ClipAddress clip) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<::InstrumentClip*>(found) : nullptr;
}

/// @brief A row for the pitch pad row @p y of melodic @p clip shows, made; a kit's pad row gets none (its rows are made
///        by the drum creator).
/// @return The row made, or null.
::NoteRow* create_shown_row(::InstrumentClip& clip, uint8_t y) {
	if (clip.output->type == OutputType::KIT) {
		return nullptr;
	}
	const auto pitch = static_cast<int16_t>(clip.getYNoteFromYDisplay(y, currentSong));
	const std::optional<project::NoteRowAddress> made =
	    create_note_row({.clip = project::ClipId{clip.id()}, .pitch = pitch});
	return made ? bridge::row_at(*currentSong, *made) : nullptr;
}

/// Per pad row, the accidental an audition on it sounds while it is held: the pitch hidden behind the row that the
/// row's held press is for.
std::array<std::optional<int16_t>, kDisplayHeight> g_hidden_auditions{};

/// @brief The pitch an audition on pad row @p y sounds, @p row_pitch being the pitch the row shows: at the strike, a
///        held press's accidental on the row if it has one, remembered until the release.
int32_t audition_pitch(bool on, uint8_t y, int32_t row_pitch) {
	std::optional<int16_t>& hidden = g_hidden_auditions[y];
	if (on) {
		hidden.reset();
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (press && press->y == y && press->accidental_pitch) {
				hidden = press->accidental_pitch;
				break;
			}
		}
	}
	const int32_t pitch = hidden.value_or(row_pitch);
	if (!on) {
		hidden.reset();
	}
	return pitch;
}

/// @brief Row @p y of @p clip sounded at @p velocity (on) or stopped, on the instrument's active clip for a kit's drum,
///        on the hidden accidental's pitch for a pad holding one.
void send(::InstrumentClip& clip, bool on, uint8_t y, uint8_t velocity, uint32_t sync_length) {
	auto* instrument = static_cast<Instrument*>(clip.output);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStack* stack = setupModelStackWithSong(memory, currentSong);
	if (instrument->type == OutputType::KIT) {
		const NoteRow* row = clip.getNoteRowOnScreen(y, currentSong);
		// No row where another clip is the active one and it cannot change.
		if (row == nullptr || row->drum == nullptr || !row->drum->lane()) {
			return;
		}
		Drum* drum = row->drum;
		// The drum plays on the active clip, which needs its own row for it.
		auto* active = static_cast<::InstrumentClip*>(instrument->getActiveClip());
		if (active == nullptr || (active != &clip && active->getNoteRowForDrum(drum) == nullptr)) {
			return;
		}
		auto* kit = static_cast<Kit*>(instrument);
		if (on) {
			kit->audition_on(*currentSong, active, *drum->lane(), velocity, zeroMPEValues);
		}
		else {
			kit->audition_off(*currentSong, active, *drum->lane());
		}
		return;
	}
	const int32_t pitch = audition_pitch(on, y, clip.getYNoteFromYDisplay(y, currentSong));
	auto* melodic = static_cast<MelodicInstrument*>(instrument);
	if (on) {
		melodic->beginAuditioningForNote(stack, pitch, velocity, zeroMPEValues, MIDI_CHANNEL_NONE, sync_length);
	}
	else {
		melodic->endAuditioningForNote(stack, pitch);
	}
}

/// @brief The host's audition primitives on the current instrument clip.
class HostAuditionVoices final : public bind::AuditionVoices {
public:
	[[nodiscard]] bind::AuditionFacts facts(project::ClipAddress address) const override {
		::InstrumentClip* clip = clip_of(address);
		if (clip == nullptr) {
			return {};
		}
		const auto* instrument = static_cast<const Instrument*>(clip->output);
		return {
		    .default_velocity = instrument->defaultVelocity,
		    .kit = instrument->type == OutputType::KIT,
		    .synth = instrument->type == OutputType::SYNTH,
		    .stopped = playbackHandler.playbackState == 0,
		    .clock_active = playbackHandler.isEitherClockActive(),
		    .record =
		        playbackHandler.shouldRecordNotesNow() && currentSong->isClipActive(clip) && clip->armedForRecording,
		    .count_in = isUIModeActive(UI_MODE_RECORD_COUNT_IN),
		    .range_picker = deluge::gui::ui::rangePickerOpen(),
		    .y_encoder_held = Buttons::isButtonPressed(deluge::hid::button::Y_ENC),
		    .quantizing = isUIModeActive(UI_MODE_QUANTIZE),
		};
	}

	void prepare(project::ClipAddress /*clip*/, bool close_nudge) override {
		if (playbackHandler.shouldRecordNotesNow()) {
			deluge::modulation::commit_take(*currentSong); // what the render changed in the take, before a row is found
		}
		if (close_nudge) {
			actionLogger.closeAction(ActionType::NOTE_NUDGE);
		}
	}

	bool make_active(project::ClipAddress /*clip*/) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		return InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible(
		    setupModelStackWithSong(memory, currentSong));
	}

	[[nodiscard]] bind::AuditionTarget target(project::ClipAddress address, uint8_t y, bool active) const override {
		::InstrumentClip* clip = clip_of(address);
		if (clip == nullptr) {
			return {};
		}
		auto* instrument = static_cast<Instrument*>(clip->output);
		const bool kit = instrument->type == OutputType::KIT;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* with_row = bridge::row_stack_on_screen(memory, *currentSong, *clip, y);
		NoteRow* row = with_row->getNoteRowAllowNull();
		// A kit's empty pad row has no drum to sound, and makes none.
		if (kit && row == nullptr) {
			return {};
		}
		bind::AuditionTarget out{.found = true};
		Drum* drum = kit ? row->drum : nullptr;
		out.drum_changed = kit && static_cast<Kit*>(instrument)->selected_drum() != drum;
		NoteRow* on_active = row;
		if (!active) {
			auto* active_clip = static_cast<::InstrumentClip*>(instrument->getActiveClip());
			on_active = kit ? active_clip->getNoteRowForDrum(drum)
			                : active_clip->getNoteRowForYNote(clip->getYNoteFromYDisplay(y, currentSong));
		}
		out.sequenced = on_active != nullptr && on_active->sequenced;
		out.droning = out.sequenced && on_active->isDroning(with_row->getLoopLength());
		return out;
	}

	void range_follow(project::ClipAddress address, uint8_t y) override {
		::InstrumentClip* clip = clip_of(address);
		if (clip == nullptr) {
			return;
		}
		deluge::gui::ui::changeRangeForNote(clip->getYNoteFromYDisplay(y, currentSong)
		                                    + static_cast<SoundInstrument*>(clip->output)->getTranspose());
	}

	void record(project::ClipAddress address, uint8_t y, std::optional<uint8_t> velocity, bool early) override {
		::InstrumentClip* clip = clip_of(address);
		if (clip == nullptr) {
			return;
		}
		auto* instrument = static_cast<Instrument*>(clip->output);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* with_row = bridge::row_stack_on_screen(memory, *currentSong, *clip, y);
		if (!velocity) {
			if (with_row->getNoteRowAllowNull() != nullptr) {
				clip->recordNoteOff(with_row);
				render_unless_scrolling(y);
			}
			return;
		}
		if (early) {
			// The count-in is nearly over: the note is taken now, to start with the take.
			const bool tails = clip->allowNoteTails(with_row);
			if (instrument->type == OutputType::KIT) {
				if (NoteRow* row = with_row->getNoteRowAllowNull(); row != nullptr && row->drum != nullptr) {
					row->drum->recordNoteOnEarly(*velocity, tails);
				}
			}
			else {
				static_cast<MelodicInstrument*>(instrument)
				    ->earlyNotes[static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong))] = {
				    .velocity = *velocity,
				    .still_active = tails,
				};
			}
			return;
		}
		// A pitch with no row yet gets one.
		if (with_row->getNoteRowAllowNull() == nullptr) {
			if (create_shown_row(*clip, y) != nullptr) {
				with_row = bridge::row_stack_on_screen(memory, *currentSong, *clip, y);
			}
		}
		if (with_row->getNoteRowAllowNull() != nullptr) {
			clip->recordNoteOn(with_row, *velocity);
			render_unless_scrolling(y);
		}
	}

	void hold(project::ClipAddress /*clip*/, uint8_t y) override { hold_shown_row(y); }

	void select(project::ClipAddress /*clip*/, uint8_t y) override { select_shown_row(y); }

	void let_go(project::ClipAddress address, uint8_t y, bool forget) override {
		model::live_note::audition_release(y);
		if (!forget) {
			return;
		}
		if (::InstrumentClip* clip = clip_of(address); clip != nullptr) {
			clip->yDisplayNoLongerAuditioning(y, currentSong);
		}
		base::notify::raise(base::notify::Dirty::GridSidebar);
	}

	void sound(project::ClipAddress address, uint8_t y, uint8_t velocity, uint32_t sync_length) override {
		if (::InstrumentClip* clip = clip_of(address); clip != nullptr) {
			send(*clip, true, y, velocity, sync_length);
		}
	}

	void silence(project::ClipAddress address, uint8_t y) override {
		if (::InstrumentClip* clip = clip_of(address); clip != nullptr) {
			send(*clip, false, y, 0, 0);
		}
	}

	void preview(bool allowed) override { instrumentClipSetFileBrowserShouldNotPreview(!allowed); }

	void enter_auditioning() override {
		if (!gui::ui::ui_mode_held(UI_MODE_AUDITIONING)) {
			note_edit::unblock_turns(note_edit::Axis::VERTICAL);
			note_edit::unblock_turns(note_edit::Axis::HORIZONTAL);
			gui::ui::publish_ui_mode(UI_MODE_AUDITIONING, true);
		}
	}

	void pressed(project::ClipAddress address, uint8_t y, bool row_changed) override {
		if (row_changed) {
			refresh_row_direction_menu();
		}
		// RECORD held: the output's resampling begins.
		if (Buttons::isButtonPressed(deluge::hid::button::RECORD)
		    && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE) {
			deluge::recording::beginOutputRecording();
			Buttons::recordButtonPressUsedUp = true;
		}
		::InstrumentClip* clip = clip_of(address);
		if (clip != nullptr && clip->output->type == OutputType::KIT) {
			const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
			select_drum(row != nullptr ? row->drum : nullptr);
		}
	}

	bind::ShownNote shown(project::ClipAddress /*clip*/, uint8_t y) override { return shown_note(y); }

	void auditions_ended() override { gui::ui::publish_ui_mode(UI_MODE_AUDITIONING, false); }

	void close_row_edits() override {
		actionLogger.closeAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT);
		actionLogger.closeAction(ActionType::NOTEROW_ROTATE);
	}

	void auditions_cancelled() override {
		gui::ui::publish_ui_mode(UI_MODE_AUDITIONING, false);
		base::notify::raise(base::notify::Dirty::GridSidebar);
	}

	void render_sidebar(uint32_t /*rows*/) override { base::notify::raise(base::notify::Dirty::GridSidebar); }

private:
	/// @brief The clip's pads drawn again for a recorded note, unless the screen scrolls.
	static void render_unless_scrolling(uint8_t /*y*/) {
		if (!gui::ui::ui_mode_held(UI_MODE_HORIZONTAL_SCROLL)) {
			base::notify::raise(base::notify::Dirty::GridMain);
		}
	}
};

/// @brief What naming a pad row does to it.
enum class RowHold : uint8_t {
	SELECT,   ///< select it without an audition
	AUDITION, ///< hold its audition, selecting it
	RESUME,   ///< hold its audition again after stopping it to change its drum or pitch
};

/// @brief What pad row @p y of the current clip shows: its row's id, or on a melodic clip with no bound row there, the
///        pitch the row shows; neither for a kit's pad row with no bound row.
struct ShownRow {
	std::optional<project::NoteRowId> row;
	std::optional<int16_t> pitch;
};

[[nodiscard]] ShownRow shown_row(::InstrumentClip& clip, uint8_t y) {
	ShownRow shown{};
	if (const ::NoteRow* row = clip.getNoteRowOnScreen(y, currentSong); row != nullptr) {
		shown.row = row->row_id();
	}
	if (!shown.row.has_value() && clip.output->type != OutputType::KIT) {
		shown.pitch = static_cast<int16_t>(clip.getYNoteFromYDisplay(y, currentSong));
	}
	return shown;
}

/// @brief Name pad row @p y of the current clip to the note-edit session as @p how says.
void hold_row(uint8_t y, RowHold how) {
	::InstrumentClip& clip = *getCurrentInstrumentClip();
	const project::ClipId id{clip.id()};
	const auto [row, pitch] = shown_row(clip, y);
	switch (how) {
	case RowHold::SELECT:
		note_edit::select_row(y, id, row, pitch);
		return;
	case RowHold::AUDITION:
		note_edit::audition_press(y, id, row, pitch);
		break;
	case RowHold::RESUME:
		note_edit::audition_resume(y, id, row, pitch);
		break;
	}
	// A kit row's drum is held in the model while its pad is, so a choking drum spares it.
	const ::NoteRow* shown = clip.getNoteRowOnScreen(y, currentSong);
	if (shown != nullptr && shown->drum != nullptr) {
		deluge::model::live_note::audition_hold(y, *shown->drum);
	}
	else {
		deluge::model::live_note::audition_release(y);
	}
}

/// @return The pad row melodic @p clip draws @p pitch on, scrolled: its own, or for an accidental hidden in a
///         scale-mode clip, the in-scale row it is drawn on (below it in a sharp key, above it in a flat one).
[[nodiscard]] int32_t pitch_display_y(::InstrumentClip& clip, int32_t pitch) {
	const int32_t shown = clip.isScaleModeClip()
	                          ? deluge::music::western::SpelledKey{currentSong->project.scale.key}.display_anchor(pitch)
	                          : pitch;
	return clip.getYVisualFromYNote(shown, currentSong) - clip.yScroll;
}

} // namespace

std::optional<int32_t> row_display_y(const project::RowAddress& row) {
	::InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return std::nullopt;
	}
	// The selected row shows where the selection does
	const bool selected = note_edit::selected_row() == row;
	const uint8_t selected_y = note_edit::selected_y().value_or(0);
	const bool kit = clip->output->type == OutputType::KIT;
	const project::ClipId id{clip->id()};
	if (const auto* address = std::get_if<project::NoteRowAddress>(&row)) {
		int32_t index = 0;
		const ::NoteRow* found = address->clip == id ? bridge::row_at(*currentSong, *address, &index) : nullptr;
		if (found == nullptr) {
			return std::nullopt;
		}
		if (selected) {
			return selected_y;
		}
		return kit ? index - clip->yScroll : pitch_display_y(*clip, found->y());
	}
	const auto& pitch = std::get<project::PitchRow>(row);
	if (kit || pitch.clip != id) {
		return std::nullopt;
	}
	if (selected) {
		return selected_y;
	}
	return pitch_display_y(*clip, pitch.pitch);
}

project::RowAddress shown_row_address(uint8_t y) {
	::InstrumentClip& clip = *getCurrentInstrumentClip();
	const project::ClipId id{clip.id()};
	const auto [row, pitch] = shown_row(clip, y);
	if (pitch.has_value()) {
		return project::PitchRow{.clip = id, .pitch = *pitch};
	}
	return project::NoteRowAddress{.clip = id, .row = row.value_or(project::NoteRowId{})};
}

void select_shown_row(uint8_t y) {
	hold_row(y, RowHold::SELECT);
}

void refresh_row_direction_menu() {
	if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
		// `soundEditor.selectedNoteRow` needs no port here: an audition selects a non-kit clip's row only, and under
		// the note-row editor on a non-kit clip the latch is always true (`ui/scenes/menu/bindings.cpp`'s note on
		// `note_row_bridge_direction`); the note editor's tree has no Play Direction item.
		if (deluge::gui::ui::noteModeCurrentMenuItemIs(deluge::gui::ui::NoteModeMenuItem::SequenceDirection)) {
			deluge::gui::ui::noteModeReadValueAgain();
		}
	}
	else if (deluge::gui::ui::portedMenuOnAuditionedRowDirection()) {
		deluge::gui::ui::noteModeReadValueAgain();
	}
}

void reselect_shown_row() {
	if (const std::optional<uint8_t> y = note_edit::selected_y()) {
		hold_row(*y, RowHold::SELECT);
	}
}

void hold_shown_row(uint8_t y) {
	hold_row(y, RowHold::AUDITION);
}

void resume_shown_row(uint8_t y) {
	hold_row(y, RowHold::RESUME);
	auditions().reassess(current_audition_clip(), y);
}

bind::AuditionVoices& audition_voices() {
	static constinit HostAuditionVoices voices;
	return voices;
}

deluge::ui::scenes::services::Auditions auditions() {
	return {deluge::gui::ui::shared_note_edit_session(), audition_voices()};
}

project::ClipAddress current_audition_clip() {
	const ::InstrumentClip* clip = getCurrentInstrumentClip();
	return {.clip_id = clip != nullptr ? clip->id() : 0};
}

bind::ShownNote shown_note(uint8_t y) {
	if (!gui::ui::clip_minder_current()) {
		return std::nullopt;
	}
	::InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip->output->type != OutputType::KIT) {
		// A chord keyboard names the chord, not the note.
		if (clip->onKeyboardScreen
		    && (clip->keyboardState.layout == project::KeyboardLayout::ChordLibrary
		        || clip->keyboardState.layout == project::KeyboardLayout::Chord)) {
			return std::nullopt;
		}
		return bind::NoteShown{.note_code = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong)),
		                       .sharps = songSpelling() == music::western::Spelling::Sharps};
	}
	Drum* drum = static_cast<Kit*>(clip->output)->selected_drum();
	if (drum == nullptr) {
		return std::nullopt;
	}
	return drum_shown(*drum);
}

} // namespace deluge::gui::shell_host
