/// @file
/// @brief The decisions the UI sends the engine: whether notes record now (`PlaybackHandler::
///        set_note_recording_allowed`) and whether an undo step may open (`ActionLogger::set_steps_allowed`).
///
/// Main's two gates read the UI at the moment of the event: `noteRecordingUIModes` against the UI mode, and
/// `getNewAction`'s `getCurrentUI() != getRootUI()` (`origin/main:src/deluge/gui/ui/ui.h`) with its note-editor,
/// note-row-editor, pattern-load and scale-list exceptions. The engine reads neither now, so the UI sends: what is held
/// at the end of each UI pass (`send_engine_decisions`, the app's pass's last call), and each change of the UI stack,
/// the shell's scene stack or the note-edit owner at once. Every example here sets the decision to the answer it must
/// NOT become, makes the one change, and reads what the engine holds. An example that passes with the sender missing
/// would be a gap; the neuters are in the ledger.

#include "app/composition.h"
#include "app/guest.h"
#include "app/hosts.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "ports/legacy_ui_modes.h"
#include "ports/load_browser_opens.h"
#include "ports/note_edit_seam.h"
#include "ports/song_menus.h"
#include "support/global_guest_menu.h"
#include "support/held_gestures.h"
#include "support/menu_over_root_up.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;

namespace {

namespace note_edit = deluge::ports::note_edit;
using deluge::ui::scenes::spec::GlobalGuestGuard;
using deluge::ui::scenes::spec::SongFixture;

/// @brief A synth song current over the instrument clip view, no mode, nothing recording; everything back afterwards.
struct World {
	SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved = currentSong;
	GlobalGuestGuard guest;
	World() {
		deluge::ui::scenes::spec::make_current(fx.song);
		deluge::app::take_down_uis();
		deluge::ui::scenes::spec::stage({});
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		actionLogger.deleteAllLogs();
	}
	World(const World&) = delete;
	World& operator=(const World&) = delete;
	~World() {
		GlobalGuestGuard::empty_guest_stack();
		deluge::app::take_down_uis();
		deluge::ui::scenes::spec::stage({});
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
bool steps_after(bool expected, Act&& act) {
	actionLogger.set_steps_allowed(!expected);
	act();
	return actionLogger.steps_allowed();
}

/// @brief As `steps_after`, for the notes decision.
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

using deluge::ui::shell::Gesture;
using deluge::ui::shell::Gestures;

/// @brief The gestures notes record under besides none: `main`'s `noteRecordingUIModes`, its zoom and scroll holding
///        nothing here.
constexpr Gestures kRecordingGestures{Gesture::Auditioning};
/// @brief Gestures notes do not record under.
constexpr std::array kOtherGestures{Gesture::SaveHeld, Gesture::NotesHeld,  Gesture::MidiLearn,
                                    Gesture::Loading,  Gesture::Stuttering, Gesture::XEncoderHeld};

/// @brief @p held staged, then a UI pass's end: the decisions sent.
void pass_ends_holding(Gestures held) {
	deluge::ui::scenes::spec::stage(held);
	deluge::gui::ui::send_engine_decisions();
}

} // namespace

// clang-format off
describe engine_decisions_notes("the notes decision the UI sends", $ {
	it("is true until a UI sends one, and the engine's default is main's with no UI", _ {
		World w;
		deluge::app::take_down_uis(); // a UI that sent "no" to the one engine does not speak for a logger that heard nothing
		ActionLogger fresh;
		expect(fresh.steps_allowed()).to_equal(true);
		expect(fresh.may_open_step(ActionType::NOTE_EDIT, false)).to_equal(true);
	});

	it("sends true as a pass ends with nothing held, or only what the recording list holds", _ {
		World w;
		expect(notes_after(true, [] { pass_ends_holding({}); })).to_equal(true);
		expect(notes_after(true, [] { pass_ends_holding(kRecordingGestures); })).to_equal(true);
	});

	it("sends false as a pass ends with any other gesture held, and true once one ends with it let go", _ {
		World w;
		for (const Gesture g : kOtherGestures) {
			expect(notes_after(false, [&] { pass_ends_holding({g}); })).to_equal(false);
			expect(notes_after(true, [] { pass_ends_holding({}); })).to_equal(true);
		}
	});

	it("sends false for a gesture held beside a recording one, as main's list refuses it", _ {
		World w;
		expect(notes_after(false, [] { pass_ends_holding({Gesture::Auditioning, Gesture::XEncoderHeld}); }))
		    .to_equal(false);
		expect(notes_after(true, [] { pass_ends_holding({Gesture::Auditioning}); })).to_equal(true);
	});

	it("stops recording notes for a mode the list does not hold, and records in the others", _ {
		World w;
		start_recording();
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
		pass_ends_holding(kRecordingGestures);
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
		for (const Gesture g : kOtherGestures) {
			pass_ends_holding({g});
			expect(playbackHandler.shouldRecordNotesNow()).to_equal(false);
		}
	});

	it("records in a count-in's last 100 ms with nothing held, as main's count-in mode allowed", _ {
		World w;
		start_recording();
		playbackHandler.ticksLeftInCountIn = 1;
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
		playbackHandler.ticksLeftInCountIn = 1 << 20;
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(false);
		playbackHandler.ticksLeftInCountIn = 1;
		pass_ends_holding({Gesture::SaveHeld});
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(false);
	});

	it("keeps recording notes with a menu up over the view, as main's list reads the mode and not the stack", _ {
		World w;
		start_recording();
		expect(openSongMenu(deluge::gui::ui::SongMenu::ClearSong)).to_equal(true);
		expect(playbackHandler.shouldRecordNotesNow()).to_equal(true);
	});
});

describe engine_decisions_steps("the undo-step decision the UI sends", $ {
	it("opens a step over the root, refuses one with the guest over it, and opens one again when it closes", _ {
		World w;
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		actionLogger.deleteAllLogs();
		expect(deluge::ui::scenes::spec::open_menu_over_root()).to_equal(true);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).to_be_null();
		deluge::app::guest().close_now();
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
	});

	it("still opens a recording's step and a menu's own edit under the guest over the root", _ {
		World w;
		expect(deluge::ui::scenes::spec::open_menu_over_root()).to_equal(true);
		expect(actionLogger.may_open_step(ActionType::RECORD, false)).to_equal(true);
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT, true)).to_equal(true);
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT, false)).to_equal(false);
	});

	it("opens no step while the arrangement records, whatever the UI says", _ {
		World w;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT, false)).to_equal(false);
	});

	it("sends as the guest opens and closes", _ {
		World w;
		expect(steps_after(false, [&] { (void)deluge::ui::scenes::spec::open_menu_over_root(); })).to_equal(false);
		expect(steps_after(true, [&] { deluge::app::guest().close_now(); })).to_equal(true);
	});

	it("sends with deluge::app::change_root, deluge::app::seat_root and deluge::app::seat_root_beneath", _ {
		World w;
		(void)deluge::ui::scenes::spec::open_menu_over_root();
		expect(steps_after(true, [&] { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); })).to_equal(true);
		(void)deluge::ui::scenes::spec::open_menu_over_root();
		expect(steps_after(true, [&] { deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip); })).to_equal(true);
		(void)deluge::ui::scenes::spec::open_menu_over_root();
		// The guest stays over the root swapped in beneath it.
		expect(steps_after(false, [&] { deluge::app::seat_root_beneath(deluge::ui::scenes::root_kind::kSession); })).to_equal(false);
	});

	it("sends false with deluge::app::take_down_uis: the song's UIs are down, and main's empty stack refuses", _ {
		World w;
		expect(steps_after(false, [&] { deluge::app::take_down_uis(); })).to_equal(false);
		expect(steps_after(true, [&] { deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip); })).to_equal(true);
	});

	it("opens a step in the note editor, the note-row editor, the pattern load and the scale list, and in no other menu", _ {
		World w;
		(void)deluge::app::open_guest();
		(void)deluge::app::application().shell();
		expect(actionLogger.steps_allowed()).to_equal(false);
		expect(steps_after(true, [&] { note_edit::take(note_edit::Surface::MENU_NOTE); })).to_equal(true);
		expect(steps_after(false, [&] { note_edit::give_up(note_edit::Surface::MENU_NOTE); })).to_equal(false);
		expect(steps_after(true, [&] { note_edit::take(note_edit::Surface::MENU_NOTE_ROW); })).to_equal(true);
		expect(steps_after(false, [&] { note_edit::give_up(note_edit::Surface::MENU_NOTE_ROW); })).to_equal(false);
	});

	it("sends as the guest's scene stack changes: a scale list or a pattern load opening and closing", _ {
		World w;
		expect(steps_after(true, [&] { (void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::SelectScale); }))
		    .to_equal(1);
		// Its close hands the board back to the root, whose decision it is again.
		expect(steps_after(true, [&] { deluge::app::application().shell().stack().pop(); })).to_equal(true);
		GlobalGuestGuard::empty_guest_stack();
		deluge::app::guest().close_now();
		expect(steps_after(false, [&] { (void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::ClearSong); }))
		    .to_equal(0);
	});

	it("sends with the pattern load: open while the clip is up, and closed", _ {
		World w;
		expect(steps_after(true, [&] {
			(void)deluge::gui::ui::openPatternLoadBrowser(deluge::gui::ui::PatternPaste::Plain);
		})).to_equal(1);
		// Its close hands the board back to the root, whose decision it is again.
		expect(steps_after(true, [&] { deluge::app::application().shell().stack().pop(); })).to_equal(true);
	});
});
// clang-format on

DELUGE_SPEC(engine_decisions_spec, engine_decisions_notes, engine_decisions_steps)
