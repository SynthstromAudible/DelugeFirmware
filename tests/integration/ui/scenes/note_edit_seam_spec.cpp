/// @file
/// @brief The legacy clip views' seam to the shell's one note-edit session (`gui/ui/note_edit_seam.h`), against the
///        real session (`shared_note_edit_session()`) and the real `instrumentClipView`.
///
/// **Covered:** a `Press` written through the seam reads back field for field from the session and from `at`;
/// `count_on_row` and `leftmost` are the session's; `end_all` empties both; an `editPadAction` press on the real view
/// puts its press, with the note's row address, in the session and its release takes it out; a session built over
/// memory that is not zero starts empty (the value-initialisation a build whose static storage is not zeroed before
/// the views' constructors run needs); the services letting go of the song empty the session, a refresh on the
/// song keeps it.

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_guest_services.h"
#include "ui/scenes/services/note_edit_session.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_probability.h"

#include "support/note_edit_rig.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>

#include "support/spec_main.h"

namespace note_edit = deluge::gui::ui::note_edit;
namespace services = deluge::ui::scenes::services;
using deluge::gui::ui::shared_note_edit_session;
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
});
// clang-format on

DELUGE_SPEC(note_edit_seam_spec, note_edit_seam_group)
