/// @file
/// @brief The decisions the UI sends the engine: whether notes record now (`PlaybackHandler::
///        set_note_recording_allowed`); and that an undo step opens whatever UI is up.
///
/// Main's notes gate reads `noteRecordingUIModes` against the UI mode at the moment of the event. The engine does not
/// read it now, so each input's writer must send: every notes example sets the decision to the answer it must NOT
/// become, makes the one write, and reads what the engine holds. An undo step is no UI's decision: it opens over any
/// overlay, but for an open preview of another kind and a recording arrangement (ActionLogger::may_open_step).

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/session_root.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "support/global_guest_menu.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::ui::scenes::spec::GlobalGuestGuard;
using deluge::ui::scenes::spec::SongFixture;

/// A UI over the root: what a legacy menu is to the stack.
class Overlay final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
};

/// @brief A synth song current over the instrument clip view, no mode, nothing recording; everything back afterwards.
/// Its teardown takes the UIs down and the engine decisions read the current UI as it does, so an example declares
/// its own UIs before its World: they outlive it.
struct World {
	SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved = currentSong;
	GlobalGuestGuard guest;
	World() {
		deluge::ui::scenes::spec::make_current(fx.song);
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&instrumentClipRootView());
		actionLogger.deleteAllLogs();
	}
	World(const World&) = delete;
	World& operator=(const World&) = delete;
	~World() {
		GlobalGuestGuard::empty_guest_stack();
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		actionLogger.deleteAllLogs();
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.playbackState = 0;
		playbackHandler.ticksLeftInCountIn = 0;
		deluge::ui::scenes::spec::make_current(saved);
	}
};

/// @brief What the engine holds as the notes decision after @p act, with the decision first set to the opposite of
///        @p expected: a write that sends nothing leaves the opposite standing.
template <typename Act>
bool notes_after(bool expected, Act&& act) {
	playbackHandler.set_note_recording_allowed(!expected);
	act();
	return playbackHandler.note_recording_allowed();
}

/// @brief A song playing and recording on its clock.
void start_recording() {
	playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	playbackHandler.recording = RecordingMode::NORMAL;
}

constexpr uint32_t kRecordingModes[] = {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL, UI_MODE_AUDITIONING};
constexpr uint32_t kOtherModes[] = {UI_MODE_HOLDING_SAVE_BUTTON, UI_MODE_NOTES_PRESSED,
                                    UI_MODE_MIDI_LEARN,          UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES,
                                    UI_MODE_STUTTERING,          UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON};

} // namespace

// clang-format off
describe engine_decisions_notes("the notes decision the UI sends", $ {
	it("is true until a UI sends one, and the engine's default is main's with no UI", _ {
		World w;
		nullifyUIs(); // a UI that sent "no" to the one engine does not speak for a logger that heard nothing
		ActionLogger fresh;
		expect(fresh.may_open_step(ActionType::NOTE_EDIT)).to_equal(true);
	});

	it("sends true as every mode the recording list holds is entered, however it is written", _ {
		World w;
		for (const uint32_t mode : kRecordingModes) {
			expect(notes_after(true, [&] { enterUIMode(mode); })).to_equal(true);
			expect(notes_after(true, [&] { exitUIMode(mode); })).to_equal(true);
			expect(notes_after(true, [&] { currentUIMode = mode; })).to_equal(true);
			expect(notes_after(true, [&] { currentUIMode |= mode; })).to_equal(true);
			currentUIMode = UI_MODE_NONE;
		}
	});

	it("sends false as any other mode is entered, and true as it is left, however it is written", _ {
		World w;
		for (const uint32_t mode : kOtherModes) {
			expect(notes_after(false, [&] { enterUIMode(mode); })).to_equal(false);
			expect(notes_after(true, [&] { exitUIMode(mode); })).to_equal(true);
			expect(notes_after(false, [&] { currentUIMode = mode; })).to_equal(false);
			expect(notes_after(true, [&] { currentUIMode = UI_MODE_NONE; })).to_equal(true);
			expect(notes_after(false, [&] { currentUIMode |= mode; })).to_equal(false);
			expect(notes_after(true, [&] { currentUIMode &= ~mode; })).to_equal(true);
			currentUIMode = UI_MODE_NONE;
		}
	});

	it("sends false for a mode held beside a recording one, as main's list refuses it", _ {
		World w;
		currentUIMode = UI_MODE_AUDITIONING;
		expect(notes_after(false, [&] { enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON); })).to_equal(false);
		expect(notes_after(true, [&] { exitUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON); })).to_equal(true);
	});

	it("stops recording notes for a mode the list does not hold, and records in the others", _ {
		World w;
		start_recording();
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
		for (const uint32_t mode : kRecordingModes) {
			currentUIMode = mode;
			expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
		}
		for (const uint32_t mode : kOtherModes) {
			currentUIMode = mode;
			expect(playbackHandler.shouldRecordNotesNow()).to_equal(false);
		}
	});

	it("records in a count-in's last 100 ms with no UI mode, as main's count-in mode allowed", _ {
		World w;
		start_recording();
		playbackHandler.ticksLeftInCountIn = 1;
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
		playbackHandler.ticksLeftInCountIn = 1 << 20;
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(false);
		playbackHandler.ticksLeftInCountIn = 1;
		currentUIMode = UI_MODE_HOLDING_SAVE_BUTTON;
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(false);
	});

	it("keeps recording notes with a menu up over the view, as main's list reads the mode and not the stack", _ {
		World w;
		start_recording();
		expect(openSongMenu(deluge::gui::ui::SongMenu::ClearSong)).to_equal(true);
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
	});
});

describe engine_decisions_steps("the undo-step decision", $ {
	it("opens a step with a UI over the root", _ {
		Overlay over;
		World w;
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		actionLogger.deleteAllLogs();
		expect(openUI(&over)).to_equal(true);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		closeUI(&over);
	});

	it("opens no step while the arrangement records, whatever the UI says", _ {
		World w;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT)).to_equal(false);
	});

	it("opens no step while a song loads, and opens one again when the load ends", _ {
		World w;
		actionLogger.set_song_loading(true);
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT)).to_equal(false);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).to_be_null();
		actionLogger.set_song_loading(false);
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT)).to_equal(true);
	});

	it("opens a step in any menu", _ {
		World w;
		(void)openUI(&shellHostUI);
		(void)shellHostUI.shell();
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		actionLogger.deleteAllLogs();
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::ClearSong);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		GlobalGuestGuard::empty_guest_stack();
		closeUI(&shellHostUI);
	});
});
// clang-format on

DELUGE_SPEC(engine_decisions_spec, engine_decisions_notes, engine_decisions_steps)
