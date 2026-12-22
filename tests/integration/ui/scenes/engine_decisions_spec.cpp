/// @file
/// @brief The decisions the UI sends the engine: whether notes record now (`PlaybackHandler::
///        set_note_recording_allowed`) and whether an undo step may open (`ActionLogger::set_steps_allowed`).
///
/// Main's two gates read the UI at the moment of the event: `noteRecordingUIModes` against the UI mode, and
/// `getNewAction`'s `getCurrentUI() != getRootUI()` with its note-editor, note-row-editor, pattern-load and scale-list
/// exceptions. The engine reads neither now, so each input's writer must send: every example here sets the decision to
/// the answer it must NOT become, makes the one write, and reads what the engine holds. An example that passes with
/// the write's sender missing would be a gap; the neuters are in the ledger.

#include "definitions_cxx.hpp"
#include "gui/ui/load_browsers.h"
#include "gui/ui/note_edit_seam.h"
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

namespace note_edit = deluge::gui::ui::note_edit;
using deluge::ui::scenes::spec::GlobalGuestGuard;
using deluge::ui::scenes::spec::SongFixture;

[[nodiscard]] int as_int(bool v) {
	return v ? 1 : 0;
}

/// A UI over the root: what a legacy menu is to the stack.
class Overlay final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
};

/// A UI that refuses to open.
class Refusing final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
	bool opened() override { return false; }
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

/// @brief What the engine holds as the steps decision after @p act, with the decision first set to the opposite of
///        @p expected: a write that sends nothing leaves the opposite standing.
template <typename Act>
int steps_after(bool expected, Act&& act) {
	actionLogger.set_steps_allowed(!expected);
	act();
	return as_int(actionLogger.steps_allowed());
}

/// @brief As `steps_after`, for the notes decision.
template <typename Act>
int notes_after(bool expected, Act&& act) {
	playbackHandler.set_note_recording_allowed(!expected);
	act();
	return as_int(playbackHandler.note_recording_allowed());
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
		expect(as_int(fresh.steps_allowed())).to_equal(1);
		expect(as_int(fresh.may_open_step(ActionType::NOTE_EDIT, false))).to_equal(1);
	});

	it("sends true as every mode the recording list holds is entered, however it is written", _ {
		World w;
		for (const uint32_t mode : kRecordingModes) {
			expect(notes_after(true, [&] { enterUIMode(mode); })).to_equal(1);
			expect(notes_after(true, [&] { exitUIMode(mode); })).to_equal(1);
			expect(notes_after(true, [&] { currentUIMode = mode; })).to_equal(1);
			expect(notes_after(true, [&] { currentUIMode |= mode; })).to_equal(1);
			currentUIMode = UI_MODE_NONE;
		}
	});

	it("sends false as any other mode is entered, and true as it is left, however it is written", _ {
		World w;
		for (const uint32_t mode : kOtherModes) {
			expect(notes_after(false, [&] { enterUIMode(mode); })).to_equal(0);
			expect(notes_after(true, [&] { exitUIMode(mode); })).to_equal(1);
			expect(notes_after(false, [&] { currentUIMode = mode; })).to_equal(0);
			expect(notes_after(true, [&] { currentUIMode = UI_MODE_NONE; })).to_equal(1);
			expect(notes_after(false, [&] { currentUIMode |= mode; })).to_equal(0);
			expect(notes_after(true, [&] { currentUIMode &= ~mode; })).to_equal(1);
			currentUIMode = UI_MODE_NONE;
		}
	});

	it("sends false for a mode held beside a recording one, as main's list refuses it", _ {
		World w;
		currentUIMode = UI_MODE_AUDITIONING;
		expect(notes_after(false, [&] { enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON); })).to_equal(0);
		expect(notes_after(true, [&] { exitUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON); })).to_equal(1);
	});

	it("stops recording notes for a mode the list does not hold, and records in the others", _ {
		World w;
		start_recording();
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(1);
		for (const uint32_t mode : kRecordingModes) {
			currentUIMode = mode;
			expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(1);
		}
		for (const uint32_t mode : kOtherModes) {
			currentUIMode = mode;
			expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(0);
		}
	});

	it("records in a count-in's last 100 ms with no UI mode, as main's count-in mode allowed", _ {
		World w;
		start_recording();
		playbackHandler.ticksLeftInCountIn = 1;
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(1);
		playbackHandler.ticksLeftInCountIn = 1 << 20;
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(0);
		playbackHandler.ticksLeftInCountIn = 1;
		currentUIMode = UI_MODE_HOLDING_SAVE_BUTTON;
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(0);
	});

	it("keeps recording notes with a menu up over the view, as main's list reads the mode and not the stack", _ {
		World w;
		start_recording();
		expect(openSongMenu(deluge::gui::ui::SongMenu::ClearSong)).to_equal(true);
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(1);
	});
});

describe engine_decisions_steps("the undo-step decision the UI sends", $ {
	it("opens a step over the root, refuses one with a UI over it, and opens one again when it closes", _ {
		Overlay over;
		World w;
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		actionLogger.deleteAllLogs();
		expect(openUI(&over)).to_equal(true);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).to_be_null();
		closeUI(&over);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
	});

	it("still opens a recording's step and a menu's own edit under a UI over the root", _ {
		Overlay over;
		World w;
		expect(openUI(&over)).to_equal(true);
		expect(as_int(actionLogger.may_open_step(ActionType::RECORD, false))).to_equal(1);
		expect(as_int(actionLogger.may_open_step(ActionType::NOTE_EDIT, true))).to_equal(1);
		expect(as_int(actionLogger.may_open_step(ActionType::NOTE_EDIT, false))).to_equal(0);
	});

	it("opens no step while the arrangement records, whatever the UI says", _ {
		World w;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		expect(as_int(actionLogger.may_open_step(ActionType::NOTE_EDIT, false))).to_equal(0);
	});

	it("sends with openUI, and again when the UI refuses to open", _ {
		Overlay over;
		Refusing refusing;
		World w;
		expect(steps_after(false, [&] { (void)openUI(&over); })).to_equal(0);
		expect(steps_after(true, [&] { closeUI(&over); })).to_equal(1);
		expect(openUI(&refusing)).to_equal(false);
		expect(as_int(actionLogger.steps_allowed())).to_equal(1);
	});

	it("sends with changeRootUI, setRootUILowLevel and swapOutRootUILowLevel", _ {
		Overlay over;
		Overlay other_root; // a root with no scene of its own: the write is all that tells the engine
		World w;
		(void)openUI(&over);
		expect(steps_after(true, [&] { changeRootUI(&other_root); })).to_equal(1);
		(void)openUI(&over);
		expect(steps_after(true, [&] { setRootUILowLevel(&instrumentClipRootView()); })).to_equal(1);
		(void)openUI(&over);
		expect(steps_after(true, [&] { swapOutRootUILowLevel(&over); })).to_equal(1);
	});

	it("sends with changeUIAtLevel and changeUISideways, and again when the change is refused", _ {
		Overlay over;
		Overlay other_root;
		Refusing refusing;
		World w;
		(void)openUI(&over);
		expect(steps_after(true, [&] { (void)changeUIAtLevel(&other_root, 0); })).to_equal(1);
		(void)openUI(&over);
		expect(steps_after(false, [&] { (void)changeUISideways(&over); })).to_equal(0);
		// Refused at the root: the write made the refusing UI the root, so the rollback is what puts it right.
		expect(changeUIAtLevel(&refusing, 0)).to_equal(false);
		expect(as_int(actionLogger.steps_allowed())).to_equal(0);
		expect(steps_after(true, [&] { closeUI(&over); })).to_equal(1);
	});

	it("sends false with nullifyUIs: the song's UIs are down, and main's empty stack refuses", _ {
		World w;
		expect(steps_after(false, [&] { nullifyUIs(); })).to_equal(0);
		expect(steps_after(true, [&] { setRootUILowLevel(&instrumentClipRootView()); })).to_equal(1);
	});

	it("opens a step in the note editor, the note-row editor, the pattern load and the scale list, and in no other menu", _ {
		World w;
		(void)openUI(&shellHostUI);
		(void)shellHostUI.shell();
		expect(as_int(actionLogger.steps_allowed())).to_equal(0);
		expect(steps_after(true, [&] { note_edit::take(note_edit::Surface::MENU_NOTE); })).to_equal(1);
		expect(steps_after(false, [&] { note_edit::give_up(note_edit::Surface::MENU_NOTE); })).to_equal(0);
		expect(steps_after(true, [&] { note_edit::take(note_edit::Surface::MENU_NOTE_ROW); })).to_equal(1);
		expect(steps_after(false, [&] { note_edit::give_up(note_edit::Surface::MENU_NOTE_ROW); })).to_equal(0);
	});

	it("sends as the guest's scene stack changes: a scale list or a pattern load opening and closing", _ {
		World w;
		expect(steps_after(true, [&] { (void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::SelectScale); }))
		    .to_equal(1);
		expect(steps_after(false, [&] { shellHostUI.shell().stack().pop(); })).to_equal(0);
		GlobalGuestGuard::empty_guest_stack();
		closeUI(&shellHostUI);
		expect(steps_after(false, [&] { (void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::ClearSong); }))
		    .to_equal(0);
	});

	it("sends with the pattern load: open while the clip is up, and closed", _ {
		World w;
		expect(steps_after(true, [&] {
			(void)deluge::gui::ui::openPatternLoadBrowser(deluge::gui::ui::PatternPaste::Plain);
		})).to_equal(1);
		expect(steps_after(false, [&] { shellHostUI.shell().stack().pop(); })).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(engine_decisions_spec, engine_decisions_notes, engine_decisions_steps)
