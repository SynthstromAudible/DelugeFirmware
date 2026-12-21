#include "ui/scenes/bind/ports/transport_actions.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/shell_host/clip_facts.h"
#include "gui/ui/shell_host/transport_actions.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/audio_clip.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/recording/foreground_recording.h"
#include "project/clip_address.h"

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/transport_actions.h"
import std.compat;

// Defined in playback/playback_handler.cpp with no declaration in its header; declared here with their defining types.
extern GlobalMIDICommand pendingGlobalMIDICommand;
extern int32_t pendingGlobalMIDICommandNumClustersWritten;

namespace deluge::gui::shell_host {
namespace {

/// The transport's actions, each the call the legacy button handling makes, popups included. PLAY, RECORD, the tempo
/// encoder and the output recording are `Buttons::buttonAction`'s (`origin/main:src/deluge/hid/buttons.cpp`); tap
/// tempo, the metronome, undo and fill are `View::buttonAction`'s (`origin/main:src/deluge/gui/views/view.cpp`).
class HostTransportActions final : public deluge::ui::scenes::bind::TransportActions {
public:
	void play() override {
		playbackHandler.playButtonPressed(kInternalButtonPressLatency, ::deluge::gui::ui::play_request());
	}
	void record() override { playbackHandler.recordButtonPressed(); }
	void tap_tempo(bool normal) override { playbackHandler.tapTempoButtonPress(normal); }
	void toggle_metronome() override { playbackHandler.toggleMetronomeStatus(); }
	void clear_tempo_automation() override { playbackHandler.commandClearTempoAutomation(); }
	void show_swing_interval() override { playbackHandler.commandDisplaySwingInterval(); }
	void show_tempo() override { playbackHandler.commandDisplayTempo(); }
	// A stopped song load is between songs: there is no clock to nudge or scale.
	void nudge_clock(int8_t offset) override {
		if (currentSong != nullptr) {
			playbackHandler.commandNudgeClock(offset);
		}
	}
	void turn_swing_interval(int8_t offset) override { playbackHandler.turnSwingInterval(offset); }
	void turn_swing_amount(int8_t offset) override { playbackHandler.turnSwingAmount(offset); }
	void edit_clock_out_scale(int8_t offset) override {
		if (currentSong != nullptr) {
			playbackHandler.commandEditClockOutScale(offset);
		}
	}
	void turn_tempo(int8_t offset, deluge::ui::scenes::bind::TempoStep step, bool song_screen) override {
		playbackHandler.turnTempo(offset, step == deluge::ui::scenes::bind::TempoStep::Fine, song_screen);
	}
	void undo(bool redo) override {
		// `View::buttonAction`'s BACK arm (`origin/main:src/deluge/gui/views/view.cpp`): the pending command, then the
		// routine that runs it at once, inside the button's handling.
		pendingGlobalMIDICommand = redo ? GlobalMIDICommand::REDO : GlobalMIDICommand::UNDO;
		// `View::buttonAction` writes `GlobalMIDICommand::PLAYBACK_RESTART` through an `extern GlobalMIDICommand`
		// declaration of this `int32_t`; that enumerator is 0 and both types are `int`-sized, so 0 is the same bits.
		pendingGlobalMIDICommandNumClustersWritten = 0;
		playbackHandler.slowRoutine();
	}
	void begin_output_recording() override { (void)deluge::recording::beginOutputRecording(); }
	void end_recording_soon() override { deluge::recording::endRecordingSoon(kInternalButtonPressLatency); }
	void stop_output_recording_at_loop_end() override {
		if (currentPlaybackMode != nullptr) {
			currentPlaybackMode->stopOutputRecordingAtLoopEnd();
		}
	}
	void select_turn_while_playing(int8_t offset) override {
		if (!playbackHandler.playbackState) {
			return;
		}
		if (currentPlaybackMode == &session) {
			if (session.launchEventAtSwungTickCount && session.switchToArrangementAtLaunchEvent) {
				sessionEditNumRepeatsTilLaunch(offset);
			}
		}
		else if (offset < 0 && playbackHandler.stopOutputRecordingAtLoopEnd) {
			playbackHandler.stopOutputRecordingAtLoopEnd = false;
			renderUIsForOled(); // the screen's resampling notice goes
		}
	}
	void fill(bool on) override {
		if (currentSong != nullptr) {
			currentSong->changeFillMode(on);
		}
	}
	void play_by_midi() override { playbackHandler.midiPlay(::deluge::gui::ui::play_request()); }
	void restart_playback() override { playbackHandler.midiRestart(); }
	void request_reversion(bool redo) override { playbackHandler.midiRequestReversion(redo); }
	void loop(bool layering) override { ::deluge::gui::ui::run_loop_command(layering); }
	void transpose(bool on, int32_t note) override { MIDITranspose::doTranspose(on, note); }
	void next_song() override { playbackHandler.midiNextSong(); }
	void grab_tempo(project::ClipAddress clip) override {
		// `AudioClipView::padAction`'s TEMPO_ENC arm (`origin/main:src/deluge/gui/views/audio_clip_view.cpp`).
		if (::AudioClip* audio = audio_clip_at(clip)) {
			playbackHandler.grabTempoFromClip(audio);
		}
	}
};

} // namespace

deluge::ui::scenes::bind::TransportActions& transport_actions() {
	static HostTransportActions actions;
	return actions;
}

} // namespace deluge::gui::shell_host
