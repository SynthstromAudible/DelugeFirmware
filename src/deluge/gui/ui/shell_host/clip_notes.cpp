/// @file
/// @brief The host's `ClipNotes`: a scene's pad notes on the current song's clips, sounded and recorded through the
///        live-note entry, with what legacy's keyboard did around each note.

#include "gui/ui/shell_host/clip_notes.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/drum_selection.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/instrument/kit.h"
#include "model/instrument/live_note.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/clip_player.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/services/auditions.h"
#include "util/sound_menu_open.h"

#include "gui/ui/shell_host/audition_voices.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/note_holds.h"
import std.compat;

namespace deluge::gui::shell_host {

namespace {

using deluge::ui::scenes::bind::NoteOnCause;
using deluge::ui::scenes::bind::PadNote;

/// @brief @p address's instrument clip in the current song, or null.
InstrumentClip* instrument_clip_at(project::ClipAddress address) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(found) : nullptr;
}

/// @brief Whether a melodic note's row on @p instrument's active clip is playing its sequence: a pad does not sound it.
bool sequenced(Instrument& instrument, int32_t note) {
	auto* active = static_cast<InstrumentClip*>(instrument.getActiveClip());
	if (active == nullptr) {
		return false;
	}
	const NoteRow* row = active->getNoteRowForYNote(note);
	return row != nullptr && deluge::players::row_sounding(*active, *row);
}

/// @brief A kit row's audition, as its audition pad's (its drum selection, recording and render), with the clip
///        scrolled so the row is on screen for it and the scroll put back.
/// @return Whether the press alerts SESSION: its clip could not be made its instrument's active one.
bool kit_audition(InstrumentClip& clip, int32_t velocity, int32_t row) {
	const int32_t y_scroll = clip.yScroll;
	clip.yScroll = (row / 8) * 8;
	const deluge::ui::scenes::bind::AuditionPress press{
	    .clip = {.clip_id = clip.id()},
	    .y = static_cast<uint8_t>(row % 8),
	    .on = velocity != 0,
	    .velocity = velocity == USE_DEFAULT_VELOCITY ? std::nullopt : std::optional{static_cast<uint8_t>(velocity)},
	};
	const deluge::ui::scenes::services::AuditionOutcome done = auditions().press(press);
	clip.yScroll = y_scroll;
	return done.alert_session;
}

using deluge::ui::scenes::bind::NoteOnResult;

class HostClipNotes final : public deluge::ui::scenes::bind::ClipNotes {
public:
	NoteOnResult note_on(PadNote note, uint8_t velocity, std::array<int16_t, 3> mpe, NoteOnCause cause) override {
		InstrumentClip* clip = instrument_clip_at(note.clip);
		if (clip == nullptr || clip->output == nullptr) {
			return {};
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStack* stack = setupModelStackWithSong(memory, currentSong);
		const bool active_on_instrument = InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible(stack);
		auto& instrument = *static_cast<Instrument*>(clip->output);

		// SESSION alerts if another clip of the same instrument is playing.
		NoteOnResult out{.alert_session = cause != NoteOnCause::Retrigger && !active_on_instrument};
		if (cause != NoteOnCause::Retrigger) {
			if (cause == NoteOnCause::SolePress && instrument.type == OutputType::SYNTH
			    && deluge::gui::ui::rangePickerOpen()) {
				deluge::gui::ui::changeRangeForNote(note.note
				                                    + static_cast<SoundInstrument&>(instrument).getTranspose());
			}
		}

		// The pad does not sound a row its sequence is playing (legacy looks the row up by the note for a kit too).
		if (sequenced(instrument, note.note)) {
			return out;
		}
		if (note.kit) {
			// A kit row's press alerts after its drum's selection, a retrigger's too.
			out.alert_session = kit_audition(*clip, velocity, note.note) || out.alert_session;
		}
		else {
			deluge::model::live_note::NoteOn on{.velocity = velocity, .in_count_in = playbackHandler.count_in_active()};
			std::ranges::copy(mpe, on.mpe.begin());
			(void)deluge::model::live_note::melodic_on(*stack->addTimelineCounter(instrument.getActiveClip()),
			                                           static_cast<MelodicInstrument&>(instrument), note.note, on,
			                                           active_on_instrument && playbackHandler.shouldRecordNotesNow());
		}

		// Resampling starts on a new press while RECORD is held.
		if (cause != NoteOnCause::Retrigger && Buttons::isButtonPressed(deluge::hid::button::RECORD)
		    && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE) {
			deluge::recording::beginOutputRecording();
			Buttons::recordButtonPressUsedUp = true;
		}
		out.sounded = true;
		return out;
	}

	void note_off(PadNote note) override {
		InstrumentClip* clip = instrument_clip_at(note.clip);
		if (clip == nullptr || clip->output == nullptr) {
			return;
		}
		auto& instrument = *static_cast<Instrument*>(clip->output);
		if (sequenced(instrument, note.note)) {
			return; // The note was started by the sequence, not this pad.
		}
		if (note.kit) {
			(void)kit_audition(*clip, 0, note.note);
			return;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStack* stack = setupModelStackWithSong(memory, currentSong);
		// The pad's clip is the current one while the keyboard shows it; a note ended after the current clip moved on
		// (`exitAuditionMode` under another clip) ends without making anything active or recording.
		const bool active_on_instrument = currentSong->getCurrentClip() == clip
		                                  && InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible(stack);
		deluge::model::live_note::melodic_off(*stack->addTimelineCounter(instrument.getActiveClip()),
		                                      static_cast<MelodicInstrument&>(instrument), note.note, kDefaultLiftValue,
		                                      active_on_instrument && playbackHandler.shouldRecordNotesNow());
	}

	void select_drum(PadNote note) override {
		InstrumentClip* clip = instrument_clip_at(note.clip);
		if (clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::KIT) {
			return;
		}
		Drum* drum = static_cast<Kit*>(clip->output)->getDrumFromNoteCode(clip, note.note);
		shell_host::select_drum(drum, true, nullptr, /*send_midi_feedback=*/false);
	}

	void set_auditioning(bool on) override {
		if (on) {
			enterUIMode(UI_MODE_AUDITIONING);
		}
		else {
			exitUIMode(UI_MODE_AUDITIONING);
		}
	}
};

} // namespace

deluge::ui::scenes::bind::ClipNotes& clip_notes() {
	static constinit HostClipNotes host;
	return host;
}

} // namespace deluge::gui::shell_host
