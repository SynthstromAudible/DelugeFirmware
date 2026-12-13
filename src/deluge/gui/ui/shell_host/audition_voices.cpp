#include "ui/scenes/bind/ports/audition_voices.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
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
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_instrument.h"
#include "ui/scenes/services/auditions.h"
#include "util/sound_menu_open.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace deluge::gui::shell_host {

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief The instrument clip @p clip names in the current song, or null.
::InstrumentClip* clip_of(project::ClipAddress clip) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<::InstrumentClip*>(found) : nullptr;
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
	const int32_t pitch =
	    instrumentClipView.accidentalRows.auditionYNote(on, y, clip.getYNoteFromYDisplay(y, currentSong));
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
			with_row = instrumentClipView.createNoteRowForYDisplay(with_row->toWithTimelineCounter(), y);
		}
		if (with_row->getNoteRowAllowNull() != nullptr) {
			clip->recordNoteOn(with_row, *velocity);
			render_unless_scrolling(y);
		}
	}

	void hold(project::ClipAddress /*clip*/, uint8_t y) override { views::clip_hold_audition(y); }

	void select(project::ClipAddress /*clip*/, uint8_t y) override { views::clip_select_display_row(y); }

	void let_go(project::ClipAddress address, uint8_t y, bool forget) override {
		model::live_note::audition_release(y);
		if (!forget) {
			return;
		}
		if (::InstrumentClip* clip = clip_of(address); clip != nullptr) {
			clip->yDisplayNoLongerAuditioning(y, currentSong);
		}
		views::clip_needs_rendering(0, 1U << y);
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
		if (!isUIModeActive(UI_MODE_AUDITIONING)) {
			note_edit::unblock_turns(note_edit::Axis::VERTICAL);
			note_edit::unblock_turns(note_edit::Axis::HORIZONTAL);
			enterUIMode(UI_MODE_AUDITIONING);
		}
	}

	void pressed(project::ClipAddress address, uint8_t y, bool row_changed) override {
		if (row_changed) {
			views::clip_refresh_note_row_menu();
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
			views::clip_set_selected_drum(row != nullptr ? row->drum : nullptr);
		}
	}

	void show(project::ClipAddress /*clip*/, uint8_t y) override { views::clip_draw_note_code(y); }

	void cancel_popup() override { display->cancelPopup(); }

	void auditions_ended() override { views::clip_auditions_ended(); }

	void close_row_edits() override {
		actionLogger.closeAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT);
		actionLogger.closeAction(ActionType::NOTEROW_ROTATE);
	}

	void auditions_cancelled() override {
		exitUIMode(UI_MODE_AUDITIONING);
		views::clip_needs_rendering(0, 0xFFFFFFFF);
	}

	void render_sidebar(uint32_t rows) override { renderingNeededRegardlessOfUI(0, rows); }

	void flush_notices() override { showQueuedNotices(); }

	void alert_session() override { indicator_leds::indicateAlertOnLed(IndicatorLED::SESSION_VIEW); }

private:
	/// @brief Row @p y of the root redrawn for a recorded note, unless the screen scrolls.
	static void render_unless_scrolling(uint8_t y) {
		if ((currentUIMode & UI_MODE_HORIZONTAL_SCROLL) == 0) {
			uiNeedsRendering(getRootUI(), 1U << y, 0);
		}
	}
};

} // namespace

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

} // namespace deluge::gui::shell_host
