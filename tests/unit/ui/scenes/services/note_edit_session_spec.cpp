#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/note_edit_session.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes::services;
using deluge::project::ClipId;
using deluge::project::NoteRowAddress;
using deluge::project::NoteRowId;
using deluge::project::NoteSpan;
using deluge::project::PitchRow;

namespace {

NoteRowAddress row(uint32_t r) {
	return {.clip = ClipId{7}, .row = NoteRowId{r}};
}

EditPress note(uint8_t x, uint8_t y, uint32_t at_ms) {
	return {.x = x, .y = y, .row = row(y), .pos = x * 96u, .length = 96, .velocity = 100, .pressed_ms = at_ms};
}

} // namespace

// clang-format off
describe note_edit_presses("services::NoteEditSession presses", ${
	it("starts empty, every slot free and nothing selected, nothing blinking, no owner", _ {
		NoteEditSession s;
		expect(s.count()).to_equal(size_t{0});
		expect(s.selected_row().has_value()).to_be_false();
		expect(s.auditioning()).to_be_false();
		expect(s.leftmost().has_value()).to_be_false();
		expect(s.first_press_ms().has_value()).to_be_false();
		expect(s.blinking()).to_be_false();
		expect(s.flash_on()).to_be_false();
		expect(s.owner().has_value()).to_be_false();
	});

	it("holds presses in slots that stay put while others go", _ {
		NoteEditSession s;
		const auto a = s.press(note(3, 1, 100));
		const auto b = s.press(note(1, 1, 110));
		expect(a.has_value()).to_be_true();
		expect(b.has_value()).to_be_true();
		expect(s.count_on_row(1)).to_equal(size_t{2});
		(void)s.release(*a);
		expect(s.count()).to_equal(size_t{1});
		expect(s.presses()[static_cast<size_t>(*b)].has_value()).to_be_true();
		expect(s.at(*b).x).to_equal(uint8_t{1});
	});

	it("refuses a ninth press", _ {
		NoteEditSession s;
		for (uint8_t i = 0; i < kMaxEditPresses; ++i) {
			expect(s.press(note(i, 0, 100)).has_value()).to_be_true();
		}
		expect(s.press(note(9, 0, 100)).has_value()).to_be_false();
	});

	it("takes a refused press as the latest press, holding nothing more", _ {
		NoteEditSession s;
		for (uint8_t i = 0; i < kMaxEditPresses; ++i) {
			(void)s.press(note(i, 0, 100));
		}
		(void)s.press(note(9, 0, 150));
		expect(s.count()).to_equal(size_t{kMaxEditPresses});
		expect(s.last_press_ms()).to_equal(std::optional<uint32_t>{150});
		expect(s.first_press_ms()).to_equal(std::optional<uint32_t>{100});
		expect(s.held_long_enough(150 + kEditPadHoldMs - 1)).to_be_false();
	});

	it("finds the leftmost press by column, then slot", _ {
		NoteEditSession s;
		(void)s.press(note(5, 2, 0));
		const auto left = s.press(note(2, 4, 0));
		(void)s.press(note(2, 6, 0));
		expect(s.leftmost()).to_equal(left);
	});

	it("counts a press as held after the hold time from the last press", _ {
		NoteEditSession s;
		(void)s.press(note(0, 0, 1000));
		expect(s.held_long_enough(1000 + kEditPadHoldMs - 1)).to_be_false();
		expect(s.held_long_enough(1000 + kEditPadHoldMs)).to_be_true();
		(void)s.press(note(1, 0, 1050));
		expect(s.held_long_enough(1000 + kEditPadHoldMs)).to_be_false();
		expect(s.first_press_ms()).to_equal(std::optional<uint32_t>{1000});
	});

	it("counts a hold across the clock's wrap", _ {
		NoteEditSession s;
		(void)s.press(note(0, 0, 0xFFFFFFF0u));
		expect(s.held_long_enough(0xFFFFFFF0u + kEditPadHoldMs - 1)).to_be_false();
		expect(s.held_long_enough(0xFFFFFFF0u + kEditPadHoldMs)).to_be_true();
	});

	it("answers nothing for a slot past the last", _ {
		NoteEditSession s;
		expect(s.release(static_cast<PressSlot>(kMaxEditPresses)).has_value()).to_be_false();
	});

	it("keeps no press deleting on release once a turn changed them", _ {
		NoteEditSession s;
		auto p = note(0, 0, 0);
		p.delete_on_release = true;
		const auto slot = s.press(p);
		s.mark_turned();
		expect(s.at(*slot).delete_on_release).to_be_false();
	});

	it("unblocks the vertical axis on any press and the horizontal on a hold's first", _ {
		NoteEditSession s;
		s.block_turns(TurnAxis::VERTICAL);
		s.block_turns(TurnAxis::HORIZONTAL);
		(void)s.press(note(0, 0, 0));
		expect(s.turns_blocked(TurnAxis::VERTICAL)).to_be_false();
		expect(s.turns_blocked(TurnAxis::HORIZONTAL)).to_be_false();
		s.block_turns(TurnAxis::VERTICAL);
		s.block_turns(TurnAxis::HORIZONTAL);
		(void)s.press(note(1, 0, 10));
		expect(s.turns_blocked(TurnAxis::VERTICAL)).to_be_false();
		expect(s.turns_blocked(TurnAxis::HORIZONTAL)).to_be_true();
	});

	it("ends every press at once", _ {
		NoteEditSession s;
		(void)s.press(note(0, 0, 0));
		(void)s.press(note(1, 1, 0));
		s.end_all();
		expect(s.count()).to_equal(size_t{0});
		expect(s.first_press_ms().has_value()).to_be_false();
	});
});

describe note_edit_audition("services::NoteEditSession audition and targets", ${
	it("holds rows, selects the last one pressed, and starts a hold clean", _ {
		NoteEditSession s;
		s.block_turns(TurnAxis::HORIZONTAL);
		s.mark_row_edited();
		s.audition_press(2, row(2));
		s.audition_press(5, row(5));
		expect(s.auditioned_rows().count()).to_equal(size_t{2});
		expect(s.selected_row()->y).to_equal(uint8_t{5});
		expect(s.row_edited()).to_be_false();
		expect(s.turns_blocked(TurnAxis::HORIZONTAL)).to_be_false();
		s.audition_release(5);
		expect(s.auditioning()).to_be_true();
		expect(s.selected_row()->y).to_equal(uint8_t{5});
		s.end_auditions();
		expect(s.auditioning()).to_be_false();
	});

	it("names each held audition's row until it is let go", _ {
		NoteEditSession s;
		s.audition_press(2, row(2));
		s.audition_press(5, row(5));
		const auto held_row = [&s](uint8_t y) {
			const std::optional<deluge::project::RowAddress> held = s.auditioned_row(y);
			return held ? std::get<NoteRowAddress>(*held) : NoteRowAddress{};
		};
		expect(held_row(2)).to_equal(row(2));
		expect(held_row(5)).to_equal(row(5));
		expect(s.auditioned_row(3).has_value()).to_be_false("row 3 is not held");
		expect(s.auditioned_row(kNoteRowsOnScreen).has_value()).to_be_false("off the screen");
		s.audition_release(5);
		expect(s.auditioned_row(5).has_value()).to_be_false("row 5 let go");
		expect(s.auditioned_row(2).has_value()).to_be_true("row 2 still held");
		s.end_auditions();
		expect(s.auditioned_row(2).has_value()).to_be_false("every audition ended");
	});

	it("selects a melodic pitch with no row by its pitch", _ {
		NoteEditSession s;
		s.audition_press(3, PitchRow{.clip = ClipId{7}, .pitch = 64});
		expect(std::holds_alternative<PitchRow>(s.selected_row()->row)).to_be_true();
	});

	it("answers no velocity for a row never auditioned", _ {
		NoteEditSession s;
		expect(s.row_velocity(4).has_value()).to_be_false();
		s.set_row_velocity(4, 0);
		expect(s.row_velocity(4)).to_equal(std::optional<uint8_t>{0});
	});

	it("ignores a row selected past the screen", _ {
		NoteEditSession s;
		s.select_row(kNoteRowsOnScreen, row(1));
		expect(s.selected_row().has_value()).to_be_false();
	});

	it("targets the held presses, else the remembered ones", _ {
		NoteEditSession s;
		const auto slot = s.press(note(2, 1, 0));
		expect(s.note_targets().size()).to_equal(size_t{1});
		expect(s.remember(*s.presses()[static_cast<size_t>(*slot)])).to_be_true();
		(void)s.release(*slot);
		const auto targets = s.note_targets();
		expect(targets.size()).to_equal(size_t{1});
		expect(targets[0]).to_equal(NoteSpan{.row = row(1), .pos = 192, .length = 0});
		s.forget_remembered();
		expect(s.note_targets().empty()).to_be_true();
	});

	it("remembers one press at a time, a press on the same target replacing its own, none past the slots", _ {
		NoteEditSession s;
		expect(s.remember(note(2, 1, 0))).to_be_true();
		expect(s.remember(note(5, 3, 0))).to_be_true();
		auto again = note(2, 1, 0);
		again.velocity = 40;
		expect(s.remember(again)).to_be_true();
		expect(s.remembered().size()).to_equal(size_t{2});
		expect(s.remembered()[0].velocity).to_equal(uint8_t{40});
		auto square = note(2, 1, 0);
		square.kind = PressKind::BLURRED_SQUARE;
		expect(s.remember(square)).to_be_true();
		expect(s.remembered().size()).to_equal(size_t{3});
		for (uint8_t x = 8; s.remembered().size() < kMaxEditPresses; ++x) {
			expect(s.remember(note(x, 0, 0))).to_be_true();
		}
		expect(s.remember(note(15, 7, 0))).to_be_false();
		expect(s.remember(again)).to_be_true();
		expect(s.remembered().size()).to_equal(kMaxEditPresses);
		expect(s.remembered().back().x).not_().to_equal(uint8_t{15});
	});

	it("shows the target that starts first in the clip, a tail press counting from its note's start", _ {
		NoteEditSession s;
		auto head = note(5, 0, 0);
		head.pos = 120;
		auto tail = note(7, 1, 0);
		tail.pos = 72; // the press is on the tail of a note that starts left of the head
		(void)s.press(head);
		(void)s.press(tail);
		expect(s.leftmost_target()->pos).to_equal(uint32_t{72});
	});

	it("shows of two blurred squares in one column the one whose first note starts first, held or kept", _ {
		// two squares from tick 0, 384 wide, on rows 0 and 1: row 0's first note at 96, row 1's at 48
		auto first = note(0, 0, 0);
		first.kind = PressKind::BLURRED_SQUARE;
		first.length = 384;
		first.first_note = 96;
		auto second = note(0, 1, 0);
		second.kind = PressKind::BLURRED_SQUARE;
		second.length = 384;
		second.first_note = 48;
		const NoteSpan expected{.row = row(1), .pos = 0, .length = 384};

		NoteEditSession held;
		(void)held.press(first);
		(void)held.press(second);
		expect(held.leftmost_target()).to_equal(std::optional{expected});

		NoteEditSession kept;
		(void)kept.remember(first);
		(void)kept.remember(second);
		expect(kept.leftmost_target()).to_equal(std::optional{expected});
	});

	it("shows a note starting at a blurred square's first note before that square, the first held on a tie", _ {
		auto square = note(0, 0, 0);
		square.kind = PressKind::BLURRED_SQUARE;
		square.length = 384;
		square.first_note = 96;
		auto later = note(1, 1, 0); // a note at 96
		auto earlier = note(0, 2, 0);
		earlier.pos = 95;

		NoteEditSession tie;
		(void)tie.press(square);
		(void)tie.press(later);
		expect(tie.leftmost_target()->row).to_equal(row(0));

		NoteEditSession before;
		(void)before.press(square);
		(void)before.press(earlier);
		expect(before.leftmost_target()->row).to_equal(row(2));
	});

	it("targets every note of a blurred square", _ {
		NoteEditSession s;
		auto p = note(0, 0, 0);
		p.kind = PressKind::BLURRED_SQUARE;
		p.length = 384;
		(void)s.press(p);
		expect(s.leftmost_target()->length).to_equal(uint32_t{384});
	});
});

describe note_edit_owner("services::NoteEditSession owner", ${
	it("lays a menu surface over the root's and lifts it back", _ {
		NoteEditSession s;
		s.take(NoteSurface::CLIP_GRID);
		s.take(NoteSurface::MENU_NOTE);
		expect(s.owner()).to_equal(std::optional{NoteSurface::MENU_NOTE});
		expect(s.root_surface()).to_equal(std::optional{NoteSurface::CLIP_GRID});
		s.give_up(NoteSurface::MENU_NOTE);
		expect(s.owner()).to_equal(std::optional{NoteSurface::CLIP_GRID});
	});

	it("replaces the root's surface and ignores a give-up by a surface that does not hold", _ {
		NoteEditSession s;
		s.take(NoteSurface::CLIP_GRID);
		s.take(NoteSurface::AUTOMATION_NOTES);
		s.give_up(NoteSurface::CLIP_GRID);
		expect(s.owner()).to_equal(std::optional{NoteSurface::AUTOMATION_NOTES});
		s.give_up(NoteSurface::AUTOMATION_NOTES);
		expect(s.owner().has_value()).to_be_false();
	});

	it("keeps the root surface that took each held audition, for its release", _ {
		NoteEditSession s;
		s.take(NoteSurface::CLIP_GRID);
		s.audition_press(3, row(3));
		s.take(NoteSurface::AUTOMATION_NOTES);
		s.audition_press(4, row(4));
		s.take(NoteSurface::MENU_NOTE_ROW);
		s.audition_press(5, row(5));
		expect(s.audition_owner(3)).to_equal(std::optional{NoteSurface::CLIP_GRID});
		expect(s.audition_owner(4)).to_equal(std::optional{NoteSurface::AUTOMATION_NOTES});
		expect(s.audition_owner(5)).to_equal(std::optional{NoteSurface::AUTOMATION_NOTES});
		s.audition_release(3);
		expect(s.audition_owner(3).has_value()).to_be_false();
	});

	it("gives an audition under a menu surface the root surface as owner", _ {
		NoteEditSession s;
		s.take(NoteSurface::CLIP_GRID);
		s.take(NoteSurface::MENU_NOTE);
		s.audition_press(2, row(2));
		expect(s.audition_owner(2)).to_equal(std::optional{NoteSurface::CLIP_GRID});
	});

	it("is back to its first state after a reset", _ {
		NoteEditSession s;
		(void)s.press(note(0, 0, 0));
		s.audition_press(1, row(1));
		s.start_blink();
		s.take(NoteSurface::AUTOMATION_PARAMS);
		s.reset();
		expect(s.count()).to_equal(size_t{0});
		expect(s.auditioning()).to_be_false();
		expect(s.blinking()).to_be_false();
		expect(s.owner().has_value()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(note_edit_session_spec, note_edit_presses, note_edit_audition, note_edit_owner)
