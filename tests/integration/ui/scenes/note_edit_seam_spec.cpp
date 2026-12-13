/// @file
/// @brief The legacy clip views' seam to the shell's one note-edit session (`gui/ui/note_edit_seam.h`), against the
///        real session (`shared_note_edit_session()`) and the real `instrumentClipView`.
///
/// **Covered:** a `Press` written through the seam reads back field for field from the session and from `at`;
/// `count_on_row` and `leftmost` are the session's; `end_all` empties both; an `editPadAction` press on the real view
/// puts its press, with the note's row address, in the session and its release takes it out; a session built over
/// memory that is not zero starts empty (the value-initialisation a build whose static storage is not zeroed before
/// the views' constructors run needs); the services letting go of the song empty the session, a refresh on the
/// song keeps it; the owner of note edits through the real views and menu: the instrument clip view's grid as it opens,
/// the automation view's note editor and overview, the menu's note editor laid over the grid and lifted on BACK, no
/// owner in the session view; a held audition's release goes to the root that took the press, a menu editor over it
/// notwithstanding.

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "ui/scenes/services/note_edit_session.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/randomize_drums.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_probability.h"

#include "support/differential/differential.h"
#include "support/global_guest_menu.h"
#include "support/note_edit_rig.h"
#include "support/song_fixture.h"
#include "support/ui_mode_guard.h"

#include "cppspec.hpp"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <variant>

#include "support/spec_main.h"

/// `Buttons::isButtonPressed` reads `buttonStates` (`hid/buttons.cpp`), which the header does not export.
namespace Buttons {
extern bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS];
} // namespace Buttons

namespace note_edit = deluge::gui::ui::note_edit;
namespace services = deluge::ui::scenes::services;
namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::gui::ui::shared_note_edit_session;
using deluge::ui::shell::ButtonId;
using deluge::ui::test::note_edit::RealNoteSelectionGuard;

namespace {

/// @brief A press whose every field differs from its default.
note_edit::Press sample_press(uint8_t x, uint8_t y) {
	return {
	    .x = x,
	    .y = y,
	    .row = {.clip = deluge::project::ClipId{7}, .row = deluge::project::NoteRowId{9}},
	    .accidental_pitch = int16_t{61},
	    .blurred = true,
	    .pos = 96,
	    .length = 48,
	    .velocity = 101,
	    .probability = 13,
	    .iterance = deluge::project::Iterance::from_preset_index(3),
	    .fill = deluge::project::FillMode::FILL,
	    .delete_on_release = true,
	    .delete_on_scroll = true,
	    .pressed_ms = note_edit::now_ms(),
	};
}

/// @brief Let go of every press however the example ends: the session is the shell's, shared by every example.
struct EndAllPresses {
	EndAllPresses() { note_edit::end_all(); }
	~EndAllPresses() { note_edit::end_all(); }
	EndAllPresses(const EndAllPresses&) = delete;
	EndAllPresses& operator=(const EndAllPresses&) = delete;
};

/// @brief Hold one legacy button for an example's lifetime, writing only what `isButtonPressed` reads.
struct HeldButton {
	deluge::hid::Button b;
	explicit HeldButton(deluge::hid::Button button) : b(button) { set(true); }
	~HeldButton() { set(false); }
	HeldButton(const HeldButton&) = delete;
	HeldButton& operator=(const HeldButton&) = delete;
	void set(bool on) const {
		const auto xy = deluge::hid::button::toXY(b);
		::Buttons::buttonStates[xy.x][xy.y] = on;
	}
};

/// @brief The shell's session put back however the example ends: every example shares it.
struct RestoreSession {
	services::NoteEditSession saved = shared_note_edit_session();
	~RestoreSession() { shared_note_edit_session() = saved; }
};

/// @brief The real views and the guest's menu driven as the note-edit differential drives them, on a fresh synth song
///        that opens on the instrument clip view; each input a tenth of a second after the last.
struct LiveViews {
	ne::Rig rig{ne::SongKind::SYNTH};
	ne::LiveSide live{rig};
	uint32_t at_ms = 0;
	LiveViews() { live.enter(); }
	void feed(const diff::Step& step) { live.feed(step, at_ms += 100); }
	void tap(ButtonId b) {
		feed(diff::Step::press(b, true));
		feed(diff::Step::press(b, false));
	}
	void down(uint8_t x, uint8_t y) { feed(diff::Step::pad(x, y, true)); }
	void up(uint8_t x, uint8_t y) { feed(diff::Step::pad(x, y, false)); }
	/// @brief Time passes to @p ms later and a frame is drawn: the timers due run (a transition's animation).
	void settle(uint32_t ms) { (void)live.frame(at_ms += ms); }
};

/// @brief The audition column, the velocity shortcut pad (the automation view's note editor, from an audition) and a
///        row with notes.
constexpr uint8_t kAuditionX = kDisplayWidth + 1;
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
constexpr uint8_t kRowY = 3;

using Surface = note_edit::Surface;

/// @brief The selected row the session holds; none before one is selected.
std::optional<deluge::project::RowAddress> selected_target() {
	const std::optional<services::SelectedRow> selected = shared_note_edit_session().selected_row();
	return selected.has_value() ? std::optional{selected->row} : std::nullopt;
}

} // namespace

// clang-format off
describe note_edit_seam_group("gui::ui::note_edit, the clip views' seam to the shell's note-edit session", $ {
	it("reads a press written through the seam back field for field from the session and from at()", _ {
		EndAllPresses presses;
		const note_edit::Press written = sample_press(5, 3);
		const std::optional<uint8_t> slot = note_edit::press(written);
		expect(slot.has_value()).to_be_true();

		const services::EditPress& held = *shared_note_edit_session().presses()[*slot];
		expect(held.x).to_equal(written.x);
		expect(held.y).to_equal(written.y);
		expect(held.row).to_equal(written.row);
		expect(held.accidental_pitch).to_equal(written.accidental_pitch);
		expect(held.kind).to_equal(services::PressKind::BLURRED_SQUARE);
		expect(held.pos).to_equal(written.pos);
		expect(held.length).to_equal(written.length);
		expect(held.velocity).to_equal(written.velocity);
		expect(held.probability).to_equal(written.probability);
		expect(held.iterance).to_equal(written.iterance);
		expect(held.fill).to_equal(written.fill);
		expect(held.delete_on_release).to_equal(written.delete_on_release);
		expect(held.delete_on_scroll).to_equal(written.delete_on_scroll);
		expect(held.pressed_ms).to_equal(written.pressed_ms);

		expect(note_edit::at(*slot)).to_equal(written);

		note_edit::Press changed = written;
		changed.blurred = false;
		changed.velocity = 20;
		note_edit::update(*slot, changed);
		expect(shared_note_edit_session().presses()[*slot]->kind).to_equal(services::PressKind::NOTE);
		expect(note_edit::at(*slot)).to_equal(changed);
	});

	it("answers count_on_row and leftmost as the session does", _ {
		EndAllPresses presses;
		(void)note_edit::press(sample_press(9, 2));
		(void)note_edit::press(sample_press(4, 2));
		(void)note_edit::press(sample_press(6, 5));

		expect(note_edit::count()).to_equal(uint8_t{3});
		expect(static_cast<size_t>(note_edit::count())).to_equal(shared_note_edit_session().count());
		expect(note_edit::count_on_row(2)).to_equal(uint8_t{2});
		expect(static_cast<size_t>(note_edit::count_on_row(2))).to_equal(shared_note_edit_session().count_on_row(2));
		expect(static_cast<size_t>(note_edit::count_on_row(5))).to_equal(shared_note_edit_session().count_on_row(5));
		expect(note_edit::leftmost()).to_equal(std::optional<uint8_t>{1});
		expect(static_cast<size_t>(*note_edit::leftmost()))
		    .to_equal(static_cast<size_t>(*shared_note_edit_session().leftmost()));
	});

	it("empties the seam and the session with end_all", _ {
		EndAllPresses presses;
		(void)note_edit::press(sample_press(1, 1));
		(void)note_edit::press(sample_press(2, 1));
		note_edit::end_all();

		expect(note_edit::count()).to_equal(uint8_t{0});
		expect(shared_note_edit_session().count()).to_equal(size_t{0});
		expect(note_edit::at(0).has_value()).to_be_false();
		expect(note_edit::first_press_ms().has_value()).to_be_false();
	});

	it("holds an editPadAction press of the real view in the session, with the note's row, until its release", _ {
		EndAllPresses presses;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);

		expect(shared_note_edit_session().count()).to_equal(size_t{1});
		const std::optional<uint8_t> slot = note_edit::leftmost();
		expect(slot.has_value()).to_be_true();
		const note_edit::Press held = *note_edit::at(*slot);
		expect(held.x).to_equal(uint8_t{0});
		expect(held.y).to_equal(uint8_t{0});
		expect(held.velocity).to_equal(uint8_t{80});
		InstrumentClip* clip = getCurrentInstrumentClip();
		NoteRow* row = clip->getNoteRowOnScreen(0, currentSong);
		expect(row).not_().to_be_null();
		const std::optional<deluge::project::NoteRowAddress> address = deluge::bridge::address_of(*clip, *row);
		expect(address.has_value()).to_be_true();
		expect(held.row).to_equal(*address);

		instrumentClipView.editPadAction(/*state=*/false, /*yDisplay=*/0, /*xDisplay=*/0,
		                                 currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		guard.pressed = false;
		expect(shared_note_edit_session().count()).to_equal(size_t{0});
	});

	it("starts empty over memory that is not zero: no press, no audition, no blink, no owner", _ {
		alignas(services::NoteEditSession) std::array<std::byte, sizeof(services::NoteEditSession)> storage;
		std::memset(storage.data(), 0xA5, storage.size());
		auto* session = new (storage.data()) services::NoteEditSession;

		expect(session->count()).to_equal(size_t{0});
		bool any_press = false;
		for (const auto& press : session->presses()) {
			any_press = any_press || press.has_value();
		}
		expect(any_press).to_be_false();
		expect(session->first_press_ms().has_value()).to_be_false();
		expect(session->last_press_ms().has_value()).to_be_false();
		expect(session->turns_blocked(services::TurnAxis::HORIZONTAL)).to_be_false();
		expect(session->turns_blocked(services::TurnAxis::VERTICAL)).to_be_false();
		expect(session->auditioning()).to_be_false();
		expect(session->selected_row().has_value()).to_be_false();
		expect(session->blinking()).to_be_false();
		expect(session->flash_on()).to_be_false();
		expect(session->remembered().empty()).to_be_true();
		expect(session->owner().has_value()).to_be_false();
		expect(session->root_surface().has_value()).to_be_false();

		session->~NoteEditSession();
	});

	it("keeps its presses through a refresh on the song and lets them go when the services let go of the song", _ {
		EndAllPresses presses;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		deluge::gui::ui::refreshShellRootFacts();
		(void)note_edit::press(sample_press(3, 4));

		deluge::gui::ui::refreshShellRootFacts();
		expect(shared_note_edit_session().count()).to_equal(size_t{1});

		deluge::gui::ui::forgetShellServicesSong();
		expect(shared_note_edit_session().count()).to_equal(size_t{0});
		deluge::gui::ui::refreshShellRootFacts();
	});

	it("holds a real audition pad's row and selects it: the row's address on a row, the pitch on an empty one", _ {
		RestoreSession restore;
		deluge::ui::scenes::spec::UiModeGuard mode;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		setRootUILowLevel(&instrumentClipView);
		guard.select_note(80); // a row at pad row 0
		instrumentClipView.editPadAction(/*state=*/false, /*yDisplay=*/0, /*xDisplay=*/0,
		                                 currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		guard.pressed = false;
		InstrumentClip* clip = getCurrentInstrumentClip();
		const std::optional<deluge::project::NoteRowAddress> address =
		    deluge::bridge::address_of(*clip, *clip->getNoteRowOnScreen(0, currentSong));
		expect(address.has_value()).to_be_true();

		HeldButton y_encoder{deluge::hid::button::Y_ENC}; // a silent audition: no synth voice
		(void)instrumentClipView.auditionPadAction(64, 0, false);
		expect(note_edit::row_auditioned(0)).to_be_true();
		expect(note_edit::auditioned_count()).to_equal(uint8_t{1});
		expect(note_edit::selected_y()).to_equal(std::optional<uint8_t>{0});
		expect(selected_target()).to_equal(std::optional<deluge::project::RowAddress>{*address});
		expect(note_edit::silent()).to_be_true();

		note_edit::set_row_velocity(0, uint8_t{90}); // as a sounding audition leaves it
		(void)instrumentClipView.auditionPadAction(0, 0, false);
		expect(note_edit::row_auditioned(0)).to_be_false();
		expect(note_edit::row_velocity(0).has_value()).to_be_false();
		expect(note_edit::silent()).to_be_false();

		(void)instrumentClipView.auditionPadAction(64, 2, false);
		expect(note_edit::selected_y()).to_equal(std::optional<uint8_t>{2});
		const deluge::project::PitchRow pitch{.clip = deluge::project::ClipId{clip->id()},
		                                      .pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(2, currentSong))};
		expect(selected_target()).to_equal(std::optional<deluge::project::RowAddress>{pitch});
		(void)instrumentClipView.auditionPadAction(0, 2, false);
		expect(note_edit::auditioned_count()).to_equal(uint8_t{0});
		expect(InstrumentClipView::selected_row_y()).to_equal(uint8_t{2}); // the selection outlives the audition
	});

	it("keeps the selected row's target the row shown at its pad row across a scroll and a new row", _ {
		RestoreSession restore;
		deluge::ui::scenes::spec::UiModeGuard mode;
		auto f = deluge::ui::scenes::spec::make_kit_song();
		for (int32_t i = 0; i < 3; ++i) {
			(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(f);
		}
		f.clip->yScroll = 0; // the drums' rows from the bottom of the screen
		setRootUILowLevel(&instrumentClipView);
		const auto address_at = [&f](int32_t index) {
			return std::optional<deluge::project::RowAddress>{deluge::bridge::address_of(*f.clip, f.clip->noteRows[index])};
		};
		deluge::gui::shell_host::select_shown_row(1);
		expect(selected_target()).to_equal(address_at(1));

		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory);
		(void)instrumentClipView.scrollVertical(1, false, stack);
		expect(f.clip->yScroll).to_equal(int32_t{1});
		expect(note_edit::selected_y()).to_equal(std::optional<uint8_t>{1});
		expect(selected_target()).to_equal(address_at(2));

		auto synth = deluge::ui::scenes::spec::make_synth_song();
		deluge::gui::shell_host::select_shown_row(2);
		expect(std::holds_alternative<deluge::project::PitchRow>(*selected_target())).to_be_true();
		ModelStackWithTimelineCounter* synth_stack = currentSong->setupModelStackWithCurrentClip(memory);
		(void)instrumentClipView.createNoteRowForYDisplay(synth_stack, 2);
		expect(selected_target())
		    .to_equal(std::optional<deluge::project::RowAddress>{deluge::bridge::address_of(
		        *synth.clip, *synth.clip->getNoteRowOnScreen(2, currentSong))});
	});

	it("toggles the session's flash each beat of the view's row-blink timer and stops it with the flash off", _ {
		RestoreSession restore;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		setRootUILowLevel(&instrumentClipView);
		instrumentClipView.blinkSelectedNoteRow();
		expect(note_edit::blinking()).to_be_true();
		expect(note_edit::flash_on()).to_be_true();
		expect(uiTimerManager.isTimerSet(TimerName::NOTE_ROW_BLINK)).to_be_true();
		deluge::ui::test::note_edit::run_timer(TimerName::NOTE_ROW_BLINK);
		expect(note_edit::flash_on()).to_be_false();
		expect(note_edit::blinking()).to_be_true();

		instrumentClipView.resetSelectedNoteRowBlinking();
		expect(note_edit::blinking()).to_be_false();
		expect(note_edit::flash_on()).to_be_false();
		expect(uiTimerManager.isTimerSet(TimerName::NOTE_ROW_BLINK)).to_be_false();
	});

	it("keeps one remembered target when a note held into the note editor is let go", _ {
		RestoreSession restore;
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		RealNoteSelectionGuard guard;
		auto f = deluge::ui::scenes::spec::make_synth_song();
		guard.select_note(80);
		expect(deluge::ui::scenes::spec::open_note_mode_over_clip_view(
		           f, deluge::ui::scenes::menu::MenuContext::Root::NoteEditor))
		    .to_be_true();
		expect(note_edit::remembered_count()).to_equal(uint8_t{0});

		deluge::gui::ui::noteModeLegacyCalls().noteEditorEditPad(0, 0, 0);
		guard.pressed = false;
		expect(note_edit::count()).to_equal(uint8_t{0});
		expect(note_edit::remembered_count()).to_equal(uint8_t{1});
		InstrumentClip* clip = getCurrentInstrumentClip();
		expect(note_edit::remembered(0).has_value()).to_be_true();
		const note_edit::Press kept = note_edit::remembered(0).value_or(note_edit::Press{.pos = 1});
		expect(std::optional{kept.row})
		    .to_equal(deluge::bridge::address_of(*clip, *clip->getNoteRowOnScreen(0, currentSong)));
		expect(kept.pos).to_equal(uint32_t{0});
		// no press is held, so the edits' targets are the remembered note's span
		const auto targets = note_edit::note_targets();
		expect(std::ssize(targets)).to_equal(1);
		if (!targets.empty()) {
			expect(targets[0].pos).to_equal(kept.pos);
			expect(targets[0].length).to_equal(note_edit::span_of(kept).length);
		}

		instrumentClipView.exitNoteEditor();
		expect(note_edit::remembered_count()).to_equal(uint8_t{0});
	});

	it("gives note edits to the instrument clip view's grid as it opens, and to no one once the session replaces it", _ {
		LiveViews views;
		expect(note_edit::owner()).to_equal(std::optional{Surface::CLIP_GRID});
		expect(note_edit::root_surface()).to_equal(std::optional{Surface::CLIP_GRID});

		views.tap(ButtonId::Session);
		views.settle(600);
		expect(getRootUI()).to_equal(&sessionView);
		expect(note_edit::owner().has_value()).to_be_false();
		expect(note_edit::root_surface().has_value()).to_be_false();
	});

	it("gives them to the automation view's overview and to its note editor, as each is shown", _ {
		LiveViews views;
		views.tap(ButtonId::Clip); // the automation view, on its overview
		expect(getRootUI()).to_equal(&automationView);
		expect(automation_on_automation_overview()).to_be_true();
		expect(note_edit::owner()).to_equal(std::optional{Surface::AUTOMATION_PARAMS});

		views.tap(ButtonId::Clip); // back to the clip view
		expect(note_edit::owner()).to_equal(std::optional{Surface::CLIP_GRID});
		views.down(kAuditionX, kRowY);
		views.down(kShortcutX, kShortcutY); // the velocity shortcut: the automation view's note editor
		views.up(kShortcutX, kShortcutY);
		views.up(kAuditionX, kRowY);
		expect(getRootUI()).to_equal(&automationView);
		expect(note_edit::owner()).to_equal(std::optional{Surface::AUTOMATION_NOTES});
	});

	it("lays the menu's note editor over the grid while it is open and lifts it on BACK", _ {
		LiveViews views;
		views.down(5, kRowY);
		views.tap(ButtonId::SelectEnc);
		expect(note_edit::owner()).to_equal(std::optional{Surface::MENU_NOTE});
		expect(note_edit::root_surface()).to_equal(std::optional{Surface::CLIP_GRID});
		expect(deluge::gui::ui::noteEditorOpen()).to_be_true();

		views.up(5, kRowY);
		views.tap(ButtonId::Back);
		expect(deluge::gui::ui::noteEditorOpen()).to_be_false();
		expect(note_edit::owner()).to_equal(std::optional{Surface::CLIP_GRID});
	});

	it("sends a held audition's release to the root that took it, with the note-row editor over that root", _ {
		LiveViews views;
		views.down(kAuditionX, kRowY);
		views.down(kShortcutX, kShortcutY);
		views.up(kShortcutX, kShortcutY);
		views.up(kAuditionX, kRowY);
		expect(note_edit::root_surface()).to_equal(std::optional{Surface::AUTOMATION_NOTES});

		note_edit::take(Surface::MENU_NOTE_ROW); // the note-row editor laid over the automation view
		views.down(kAuditionX, kRowY);
		expect(note_edit::owner()).to_equal(std::optional{Surface::MENU_NOTE_ROW});
		expect(note_edit::audition_owner(kRowY)).to_equal(std::optional{Surface::AUTOMATION_NOTES});
		expect(deluge::gui::ui::audition_release_on(*note_edit::audition_owner(kRowY), kRowY))
		    .to_equal(ActionResult::DEALT_WITH);
		expect(note_edit::row_auditioned(kRowY)).to_be_false();
		note_edit::give_up(Surface::MENU_NOTE_ROW);
		matrixDriver.padStates[kAuditionX][kRowY] = false;
	});

	it("sends a quantize audition taken by the clip grid back to the clip grid from under the automation view", _ {
		const uint32_t quantize = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize,
		                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
		{
			LiveViews views;
			views.down(kAuditionX, kRowY);
			views.feed(diff::Step::turn(deluge::ui::widgets::core::EncoderRole::Tempo, 1)); // quantize begins
			expect(isUIModeActive(UI_MODE_QUANTIZE)).to_be_true();
			views.down(kShortcutX, kShortcutY); // the velocity shortcut: the automation view's note editor
			views.up(kShortcutX, kShortcutY);
			expect(getRootUI()).to_equal(&automationView);
			expect(note_edit::root_surface()).to_equal(std::optional{Surface::AUTOMATION_NOTES});
			expect(note_edit::audition_owner(kRowY)).to_equal(std::optional{Surface::CLIP_GRID});

			views.up(kAuditionX, kRowY); // the release ends the audition and quantize together, on the clip grid
			expect(note_edit::row_auditioned(kRowY)).to_be_false();
			expect(note_edit::audition_owner(kRowY).has_value()).to_be_false();
			expect(isUIModeActive(UI_MODE_QUANTIZE)).to_be_false();
		}
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, quantize);
	});

	it("names no root for a held audition pressed with no clip view as the root", _ {
		RestoreSession restore;
		note_edit::end_auditions();
		note_edit::give_up(Surface::CLIP_GRID);
		note_edit::take(Surface::MENU_NOTE);
		note_edit::audition_press(1, deluge::project::ClipId{1}, std::nullopt, std::nullopt);
		expect(note_edit::audition_owner(1).has_value()).to_be_false();
		note_edit::end_auditions();
	});

	it("names the held audition rows in the randomizer's request", _ {
		RestoreSession restore;
		deluge::ui::scenes::spec::UiModeGuard mode;
		auto f = deluge::ui::scenes::spec::make_kit_song();
		for (int32_t i = 0; i < 3; ++i) {
			(void)deluge::ui::scenes::spec::add_drum<SoundDrum>(f);
		}
		const deluge::project::ClipId clip{f.clip->id()};
		note_edit::end_auditions();
		note_edit::audition_press(0, clip, std::nullopt, std::nullopt);
		note_edit::audition_press(2, clip, std::nullopt, std::nullopt);
		enterUIMode(UI_MODE_AUDITIONING);

		const deluge::gui::RandomizeRequest request = deluge::gui::randomize_request();
		expect(request.auditioning).to_be_true();
		expect(request.auditioned).to_equal(std::bitset<kDisplayHeight>{0b101});
		note_edit::end_auditions();
	});
});
// clang-format on

DELUGE_SPEC(note_edit_seam_spec, note_edit_seam_group)
