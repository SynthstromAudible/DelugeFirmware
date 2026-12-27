/// @file
/// @brief What a learned MIDI global command does in each state the UI can be in, through the app's one MIDI entry
///        (`PlaybackHandler::dispatchReceivedMidi`): the command's gate, and its engine action once the gate lets it
///        by. The expectations are `origin/main`'s `tryGlobalMIDICommands`, which asked the UI as follows:
///
/// - PLAY, PLAYBACK_RESTART, FILL, TRANSPOSE, NEXT_SONG and SHIFT ask nothing.
/// - RECORD asks that the UI mode is none, horizontal zoom or scroll, auditioning or count-in, and that the root's own
///   hold does not refuse.
/// - TAP asks that the current UI is the root and the mode is none, always taps the normal way, and ignores SHIFT.
/// - UNDO, REDO, LOOP and LAYER ask `ActionLogger::allowedToDoReversion` (the current UI is the root, and the mode is
///   none, auditioning, an arranger row held, a clip pressed in the song view or the horizontal encoder held); LOOP and
///   LAYER also pass in a record count-in.
/// - A stem export held its own UI mode, which closed every gate that asks for a mode.

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/buttons.h"
#include "hid/display/oled_canvas/canvas.h"
#include "io/midi/midi_engine.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_song_settings.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/device_settings.h"
#include "support/held_gestures.h"
#include "support/midi_live_group.h"
#include "support/midi_settings_held.h"
#include "support/received_midi.h"
#include "support/spec_device.h"
#include "support/stem_export_run.h"

#include "support/song_fixture.h"

#include <cstdint>

#include "support/current_song.h"

#include "ui/shell/gesture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.midi.protocol;

using namespace CppSpec;
using deluge::project::GlobalCommand;

// Defined in playback/playback_handler.cpp with no declaration in its header.
extern GlobalMIDICommand pendingGlobalMIDICommand;

namespace {

/// @brief A cable this spec owns.
struct SpecCable final : deluge::ui::test::SpecDevice {
	SpecCable() : SpecDevice("midi commands") {}
};

SpecCable& cable() {
	static SpecCable instance;
	return instance;
}

/// @brief A UI that is never anything but a bare root.
struct BareUI final : UI {
	bool opened() override { return true; }
	void renderOLED(deluge::hid::display::oled_canvas::Canvas&) override {}
	UIType getUIType() override { return UIType::NONE; }
};

constexpr uint8_t kNote = 50;

/// @brief The state of the app for one example: a song with no tracks, a bare root UI as the only open UI, no UI mode,
///        no learned commands but the ones the example binds, nothing playing and nothing recording.
struct Rig {
	deluge::test::midi_settings::Held settings;
	Song* saved_song = currentSong;
	Song* song = deluge::ui::scenes::spec::detail::make_bare_song();
	BareUI root;
	const deluge::ui::shell::Gestures saved_mode = deluge::ui::scenes::spec::staged();

	Rig() {
		deluge::test::make_current(song);
		deluge::test::midi_settings::clear_commands();
		nullifyUIs();
		setRootUILowLevel(&root);
		deluge::ui::scenes::spec::stage({});
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.ticksLeftInCountIn = 0;
		pendingGlobalMIDICommand = GlobalMIDICommand::NONE;
	}
	~Rig() {
		// A run of taps ends 1100 ms after its last tap, when the slow routine next runs.
		AudioEngine::audioSampleTimer += 5000 * 44;
		playbackHandler.slowRoutine();
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.ticksLeftInCountIn = 0;
		pendingGlobalMIDICommand = GlobalMIDICommand::NONE;
		deluge::ui::scenes::spec::stage(saved_mode);
		nullifyUIs();
		deluge::test::make_current(saved_song);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Bind @p command to a note on the cable's channel 0.
	void bind(GlobalCommand command) const { deluge::test::midi_settings::learn_command(command, &cable(), 0, kNote); }
	/// @brief The note-on of the bound note.
	void press() const {
		bool thru = false;
		deluge::test::received::note(deluge::test::group_of(cable()), true, 0, kNote, 100, &thru);
	}
	/// @brief The note-off of the bound note.
	void release() const {
		bool thru = false;
		deluge::test::received::note(deluge::test::group_of(cable()), false, 0, kNote, 0, &thru);
	}
};

/// @brief What a RECORD or LOOP left the recording mode as, named so an expectation reads as a state.
enum class Rec : uint8_t { Off, Normal, Arrangement };

Rec recording_of() {
	switch (playbackHandler.recording) {
	case RecordingMode::NORMAL:
		return Rec::Normal;
	case RecordingMode::ARRANGEMENT:
		return Rec::Arrangement;
	default:
		return Rec::Off;
	}
}

enum class Pending : uint8_t { None, Undo, Redo, Other };

Pending pending_of() {
	switch (pendingGlobalMIDICommand) {
	case GlobalMIDICommand::NONE:
		return Pending::None;
	case GlobalMIDICommand::UNDO:
		return Pending::Undo;
	case GlobalMIDICommand::REDO:
		return Pending::Redo;
	default:
		return Pending::Other;
	}
}

/// @brief Whether playback runs, as a state.
enum class Play : uint8_t { Stopped, Playing };

Play play_of() {
	return playbackHandler.playbackState != 0 ? Play::Playing : Play::Stopped;
}

/// @brief Whether something is held, as a state.
enum class Held : uint8_t { No, Yes };

Held held_of(bool on) {
	return on ? Held::Yes : Held::No;
}

/// @brief How many undo steps the log holds.
int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		++n;
	}
	return n;
}

/// @brief One undo step on the current song: a tempo change.
void make_step() {
	const uint64_t big = uint64_t{currentSong->getTimePerTimerTickRounded() + 1} << 32;
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetSongSettings tempo{[big](Song& song) { song.setTimePerTimerTick(big); }};
	(void)deluge::edits::apply(ctx, tempo, {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
	actionLogger.closeAction(ActionType::TEMPO_CHANGE);
}

/// @brief A record count-in under way: no UI mode, only playback's own fact.
void count_in() {
	playbackHandler.playbackState = 1;
	playbackHandler.ticksLeftInCountIn = 96;
}

} // namespace

// clang-format off
describe midi_play("a learned MIDI PLAY command", $ {
		it("plays in a mode that refuses RECORD: it asks the UI nothing", _ {
			Rig rig;
			rig.bind(GlobalCommand::PLAY);
			deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
			rig.press();
			expect(play_of()).to_equal(Play::Playing);
		});
		it("plays from a clean root", _ {
			Rig rig;
			rig.bind(GlobalCommand::PLAY);
			rig.press();
			expect(play_of()).to_equal(Play::Playing);
		});
});

describe midi_record("a learned MIDI RECORD command", $ {
		it("toggles recording from a clean root", _ {
			Rig rig;
			rig.bind(GlobalCommand::RECORD);
			rig.press();
			expect(recording_of()).to_equal(Rec::Normal);
		});
		it("toggles with what the RECORD button allows held: an audition", _ {
			Rig rig;
			rig.bind(GlobalCommand::RECORD);
			deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
			rig.press();
			expect(recording_of()).to_equal(Rec::Normal);
		});
		it("toggles nothing in a mode the RECORD button refuses", _ {
			Rig rig;
			rig.bind(GlobalCommand::RECORD);
			deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
			rig.press();
			expect(recording_of()).to_equal(Rec::Off);
		});
		it("toggles nothing while a stem export runs", _ {
			Rig rig;
			rig.bind(GlobalCommand::RECORD);
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			const Rec during_start = recording_of();
			rig.press();
			expect(recording_of()).to_equal(during_start);
		});
});

/// @brief Whether the shell has been told since its last look that the transport LEDs' state moved.
static bool transport_leds_raised() {
	namespace notify = deluge::base::notify;
	return notify::dirty().drain(notify::DirtyConsumer::Shell).has(notify::Dirty::TransportLeds);
}

describe midi_transport_leds("a learned MIDI command that moves PLAY, RECORD or TAP TEMPO tells the shell, which draws them", $ {
		it("tells the shell when RECORD turns on, and when it turns off", _ {
			Rig rig;
			rig.bind(GlobalCommand::RECORD);
			(void)transport_leds_raised();
			rig.press();
			rig.release();
			expect(static_cast<int>(transport_leds_raised())).to_equal(1);
			rig.press();
			rig.release();
			expect(recording_of()).to_equal(Rec::Off);
			expect(static_cast<int>(transport_leds_raised())).to_equal(1);
		});
		it("tells the shell when PLAY starts playback", _ {
			Rig rig;
			rig.bind(GlobalCommand::PLAY);
			(void)transport_leds_raised();
			rig.press();
			expect(static_cast<int>(transport_leds_raised())).to_equal(1);
		});
		it("tells the shell when a run of taps starts and when it ends", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			(void)transport_leds_raised();
			rig.press();
			rig.release();
			expect(static_cast<int>(transport_leds_raised())).to_equal(1);
			AudioEngine::audioSampleTimer += 5000 * 44;
			playbackHandler.slowRoutine();
			expect(playbackHandler.tap_presses()).to_equal(0);
			expect(static_cast<int>(transport_leds_raised())).to_equal(1);
		});
});

describe midi_tap("a learned MIDI TAP command", $ {
		it("taps from a clean root", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			rig.press();
			expect(playbackHandler.tap_presses()).to_equal(1);
		});
		it("taps the normal way with SHIFT held: it does not toggle the metronome", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			Buttons::commandToggleShift(true);
			const bool metronome = playbackHandler.metronomeOn;
			rig.press();
			Buttons::commandToggleShift(false);
			expect(playbackHandler.tap_presses()).to_equal(1);
			expect(playbackHandler.metronomeOn).to_equal(metronome);
		});
		it("taps nothing in a UI mode", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
			rig.press();
			expect(playbackHandler.tap_presses()).to_equal(0);
		});
		it("taps nothing in a record count-in", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			count_in();
			rig.press();
			expect(playbackHandler.tap_presses()).to_equal(0);
		});
		it("taps nothing while a stem export runs", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			rig.press();
			expect(playbackHandler.tap_presses()).to_equal(0);
		});
		it("taps nothing while a UI is open over the root", _ {
			Rig rig;
			rig.bind(GlobalCommand::TAP);
			BareUI over;
			openUI(&over);
			rig.press();
			closeUI(&over);
			expect(playbackHandler.tap_presses()).to_equal(0);
		});
});

describe midi_loop("a learned MIDI LOOP and LAYER command", $ {
		it("LOOP starts recording and playing from a clean root", _ {
			Rig rig;
			rig.bind(GlobalCommand::LOOP);
			rig.press();
			expect(play_of()).to_equal(Play::Playing);
			expect(recording_of()).to_equal(Rec::Normal);
		});
		it("LAYER starts recording and playing from a clean root", _ {
			Rig rig;
			rig.bind(GlobalCommand::LOOP_CONTINUOUS_LAYERING);
			rig.press();
			expect(play_of()).to_equal(Play::Playing);
			expect(recording_of()).to_equal(Rec::Normal);
		});
		it("LOOP and LAYER do nothing in a mode reversion refuses", _ {
			for (const GlobalCommand command : {GlobalCommand::LOOP, GlobalCommand::LOOP_CONTINUOUS_LAYERING}) {
				Rig rig;
				rig.bind(command);
				deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
				rig.press();
				expect(play_of()).to_equal(Play::Stopped);
			}
		});
		it("LOOP and LAYER end a record count-in, which they are allowed in whatever the mode", _ {
			for (const GlobalCommand command : {GlobalCommand::LOOP, GlobalCommand::LOOP_CONTINUOUS_LAYERING}) {
				Rig rig;
				rig.bind(command);
				count_in();
				deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
				rig.press();
				expect(play_of()).to_equal(Play::Stopped);
			}
		});
		it("LOOP and LAYER do nothing while a stem export runs", _ {
			for (const GlobalCommand command : {GlobalCommand::LOOP, GlobalCommand::LOOP_CONTINUOUS_LAYERING}) {
				Rig rig;
				rig.bind(command);
				const deluge::ui::test::StemExportGuard guard;
				guard.start_mixdown();
				rig.press();
				expect(play_of()).to_equal(Play::Stopped);
			}
		});
});

describe midi_undo("a learned MIDI UNDO and REDO command", $ {
		it("are asked for from a clean root", _ {
			Rig rig;
			rig.bind(GlobalCommand::UNDO);
			rig.press();
			expect(pending_of()).to_equal(Pending::Undo);
			pendingGlobalMIDICommand = GlobalMIDICommand::NONE;
			rig.bind(GlobalCommand::REDO);
			rig.press();
			expect(pending_of()).to_equal(Pending::Redo);
		});
		it("are asked for with what reversion allows held", _ {
			for (const deluge::ui::shell::Gesture held : {deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::ArrangementRowHeld, deluge::ui::shell::Gesture::XEncoderHeld}) {
				Rig rig;
				rig.bind(GlobalCommand::UNDO);
				deluge::ui::scenes::spec::stage({held});
				rig.press();
				expect(pending_of()).to_equal(Pending::Undo);
			}
		});
		it("are not asked for in a mode reversion refuses", _ {
			Rig rig;
			rig.bind(GlobalCommand::UNDO);
			deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
			rig.press();
			expect(pending_of()).to_equal(Pending::None);
		});
		it("are not asked for in a record count-in", _ {
			Rig rig;
			rig.bind(GlobalCommand::UNDO);
			count_in();
			rig.press();
			expect(pending_of()).to_equal(Pending::None);
		});
		it("run an undo left pending on a busy card from a clean root", _ {
			Rig rig;
			actionLogger.deleteAllLogs();
			make_step();
			expect(undo_steps()).to_equal(1, "the control's step");
			pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
			playbackHandler.slowRoutine();
			expect(undo_steps()).to_equal(0);
			actionLogger.deleteAllLogs();
		});
		it("leave an undo pending on a busy card undone once a record count-in has begun", _ {
			Rig rig;
			actionLogger.deleteAllLogs();
			make_step();
			pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
			count_in();
			playbackHandler.slowRoutine();
			expect(undo_steps()).to_equal(1);
			actionLogger.deleteAllLogs();
		});
		it("are not asked for while a stem export runs", _ {
			Rig rig;
			rig.bind(GlobalCommand::REDO);
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			rig.press();
			expect(pending_of()).to_equal(Pending::None);
		});
		it("are not asked for while a UI is open over the root", _ {
			Rig rig;
			rig.bind(GlobalCommand::UNDO);
			BareUI over;
			openUI(&over);
			rig.press();
			closeUI(&over);
			expect(pending_of()).to_equal(Pending::None);
		});
});

describe midi_fill("a learned MIDI FILL command", $ {
		it("holds fill while the note is held, in a mode that refuses RECORD", _ {
			Rig rig;
			rig.bind(GlobalCommand::FILL);
			deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
			rig.press();
			expect(held_of(rig.song->isFillModeActive())).to_equal(Held::Yes);
			rig.release();
			expect(held_of(rig.song->isFillModeActive())).to_equal(Held::No);
		});
});

describe midi_shift("a learned MIDI SHIFT command", $ {
		it("holds the legacy SHIFT while the note is held", _ {
			Rig rig;
			rig.bind(GlobalCommand::SHIFT);
			rig.press();
			const Held during = held_of(Buttons::isShiftButtonPressed());
			rig.release();
			expect(during).to_equal(Held::Yes);
			expect(held_of(Buttons::isShiftButtonPressed())).to_equal(Held::No);
		});
		it("is the shell's SHIFT too, which is what the scenes read", _ {
			Rig rig;
			rig.bind(GlobalCommand::SHIFT);
			rig.press();
			const Held during = held_of(deluge::gui::ui::shellRuntime().shell().lowering().shift());
			rig.release();
			expect(during).to_equal(Held::Yes);
			expect(held_of(deluge::gui::ui::shellRuntime().shell().lowering().shift())).to_equal(Held::No);
		});
});
// clang-format on

DELUGE_SPEC(midi_commands_spec, midi_play, midi_record, midi_transport_leds, midi_tap, midi_loop, midi_undo, midi_fill,
            midi_shift)
