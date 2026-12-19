/// @file
/// @brief The note editor and note-row editor menu trees
///        (`ui/scenes/menu/nodes/note.h`), tested over a recording note-edit port (`RecordingNoteEdits`,
///        `support/note_edit_fakes.h`) and a note-edit session holding one note and one audition, and their shape
///        against main's note editors.
///
/// Covered:
///
///   * every leaf's `bindings::read` reads the session's leftmost note target or selected row through the port;
///   * every `adjust` passes its offset through to the port unchanged, onto the session's targets;
///   * every value `set` (the two divisors, the sixteen step toggles) computes legacy's own mask;
///   * each guard (`permitted_note`/`permitted_row`) refuses and raises its literal popup;
///   * each step toggle's `relevant` follows the divisor, including the "OFF, index 0" case;
///   * a melodic pitch with no row shows the row a write would make, and asks the port nothing;
///   * `note_iterance`/`note_row_iterance`'s `select_chain` resolves only on
///     `deluge::project::kCustomIterancePreset`;
///   * the three `value_text` hooks produce legacy's strings, including
///     probability's latching and fill's strike;
///   * the shape: each root and custom root has the child count main's note editors have (4, 4, 9, 9);
///   * `validate_tree` over `kAllRoots` reports nothing about any node this file declares.
///
#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/validate.h"
#include "ui/scenes/services/note_edit_session.h"

#include "project/iterance.h"

#include "support/note_edit_fakes.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include "gui/l10n/strings.h"

#include "support/matchers/address_of.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using deluge::project::Iterance;

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace bindings = deluge::ui::scenes::menu::bindings;
namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
using deluge::ui::scenes::menu::Node;
using deluge::ui::scenes::menu::ValueText;
using deluge::ui::scenes::menu::ValueTextUse;
using deluge::ui::scenes::services::EditPress;
using deluge::ui::scenes::services::NoteEditSession;
using deluge::ui::scenes::services::NoteSurface;
using String = deluge::l10n::String;
using deluge::test::matchers::address_of;

namespace {

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
}

std::string value_text_string(const menu::ValueTextFn fn, const menu::MenuContext& ctx, int32_t value,
                              ValueTextUse use) {
	char buffer[32] = {};
	const ValueText t = fn(ctx, value, use, std::span<char>(buffer, sizeof(buffer)));
	return std::string(buffer, t.length);
}

/// @brief The held note's row and the auditioned row.
constexpr project::NoteRowAddress kNoteRow{.clip = project::ClipId{1}, .row = project::NoteRowId{2}};
constexpr project::NoteRowAddress kRow{.clip = project::ClipId{1}, .row = project::NoteRowId{3}};
/// @brief The held note.
constexpr project::NoteSpan kNote{.row = kNoteRow, .pos = 48, .length = 0};

/// @brief A recording port and a session holding a note (`kNote`) and an audition (`kRow`) under a menu editor, as the
///        menu stacked at its root lays them, and a context over them.
struct Leaves {
	spec::RecordingNoteEdits edits;
	NoteEditSession session;
	menu::MenuContext ctx{};

	/// @param note Whether the session holds the note. @param row The row the session's audition selects, if any.
	/// @param editor The menu editor that takes note edits.
	explicit Leaves(bool note = true, std::optional<project::RowAddress> row = project::RowAddress{kRow},
	                NoteSurface editor = NoteSurface::MENU_NOTE) {
		session.take(editor);
		if (note) {
			(void)session.press(EditPress{.x = 3, .y = 1, .row = kNoteRow, .pos = kNote.pos});
			edits.probabilities[kNote] = project::kProbabilityValueCount; // a note is under the press
		}
		if (row.has_value()) {
			session.audition_press(2, *row);
		}
		ctx.ports.note_edits = &edits;
		ctx.ports.note_session = &session;
	}
	Leaves(const Leaves&) = delete;
	Leaves& operator=(const Leaves&) = delete;

	void note_iterance(Iterance iterance) { edits.iterances[kNote] = iterance; }
	void row_iterance(Iterance iterance) { edits.row_iterances[project::RowAddress{kRow}] = iterance; }
	/// @return The last call the port took.
	[[nodiscard]] std::string last() const { return edits.calls.empty() ? std::string{} : edits.calls.back(); }
};

} // namespace

// clang-format off
describe note_nodes_port("scenes::menu note editor/note-row editor: the port's reads and writes", $ {
	it("reads and adjusts note_velocity on the held note, offset unchanged", _ {
		Leaves l;
		l.edits.velocities[kNote] = 42;
		expect(bindings::read(nodes::note_velocity, l.ctx)).to_equal(int32_t(42));
		expect(l.edits.calls).to_equal(std::vector<std::string>{"velocity 1.2@48"});

		bindings::adjust(nodes::note_velocity, l.ctx, 7);
		expect(l.last()).to_equal(std::string{"change_notes VELOCITY 1.2@48 +7 change"});
		bindings::adjust(nodes::note_velocity, l.ctx, -3);
		expect(l.last()).to_equal(std::string{"change_notes VELOCITY 1.2@48 -3 change"});
	});

	it("reads and adjusts note_editor_probability on the held note, offset unchanged", _ {
		Leaves l;
		l.edits.probabilities[kNote] = 15;
		expect(bindings::read(nodes::note_editor_probability, l.ctx)).to_equal(int32_t(15));
		bindings::adjust(nodes::note_editor_probability, l.ctx, 2);
		expect(l.last()).to_equal(std::string{"change_notes PROBABILITY 1.2@48 +2 change"});
	});

	it("reads note_iterance as a preset index", _ {
		Leaves l;
		l.note_iterance(project::kIteranceOff);
		expect(bindings::read(nodes::note_iterance, l.ctx)).to_equal(int32_t(0));

		l.note_iterance(Iterance{2, 0b1}); // preset 3, "1of2" (after FIRST and LAST)
		expect(bindings::read(nodes::note_iterance, l.ctx)).to_equal(int32_t(3));

		l.note_iterance(Iterance{1, 1}); // "1of1" is not itself a preset row
		expect(bindings::read(nodes::note_iterance, l.ctx)).to_equal(int32_t(deluge::project::kCustomIterancePreset));

		bindings::adjust(nodes::note_iterance, l.ctx, 4);
		expect(l.last()).to_equal(std::string{"change_notes ITERANCE 1.2@48 +4 change"});
	});

	it("reads and adjusts note_fill on the held note, offset unchanged", _ {
		Leaves l;
		l.edits.fills[kNote] = project::FillMode::NOT_FILL;
		expect(bindings::read(nodes::note_fill, l.ctx)).to_equal(int32_t(std::to_underlying(project::FillMode::NOT_FILL)));
		bindings::adjust(nodes::note_fill, l.ctx, 1);
		expect(l.last()).to_equal(std::string{"change_notes FILL 1.2@48 +1 change"});
	});

	it("reads and adjusts the note-row leaves on the selected row", _ {
		Leaves l{true, project::RowAddress{kRow}, NoteSurface::MENU_NOTE_ROW};
		l.edits.row_probabilities[project::RowAddress{kRow}] = 11;
		expect(bindings::read(nodes::note_row_probability, l.ctx)).to_equal(int32_t(11));
		bindings::adjust(nodes::note_row_probability, l.ctx, 6);
		expect(l.last()).to_equal(std::string{"change_row PROBABILITY 1.3 +6 change"});

		l.row_iterance(Iterance{3, 0b100}); // preset 7, "3of3"
		expect(bindings::read(nodes::note_row_iterance, l.ctx)).to_equal(int32_t(7));
		bindings::adjust(nodes::note_row_iterance, l.ctx, -2);
		expect(l.last()).to_equal(std::string{"change_row ITERANCE 1.3 -2 change"});

		l.edits.row_fills[project::RowAddress{kRow}] = project::FillMode::FILL;
		expect(bindings::read(nodes::note_row_fill, l.ctx)).to_equal(int32_t(std::to_underlying(project::FillMode::FILL)));
		bindings::adjust(nodes::note_row_fill, l.ctx, 1);
		expect(l.last()).to_equal(std::string{"change_row FILL 1.3 +1 change"});
	});

	it("shows a pitch with no row as the row a write would make, asking the port nothing", _ {
		Leaves l{true, project::RowAddress{project::PitchRow{.clip = project::ClipId{1}, .pitch = 64}},
		         NoteSurface::MENU_NOTE_ROW};
		expect(bindings::read(nodes::note_row_probability, l.ctx)).to_equal(int32_t(project::kProbabilityValueCount));
		expect(bindings::read(nodes::note_row_iterance, l.ctx)).to_equal(int32_t(project::kIterancePresetOff));
		expect(bindings::read(nodes::note_row_fill, l.ctx)).to_equal(int32_t(std::to_underlying(project::FillMode::OFF)));
		expect(l.edits.calls.empty()).to_be_true();

		bindings::adjust(nodes::note_row_probability, l.ctx, -1);
		expect(l.last()).to_equal(std::string{"change_row PROBABILITY 1:p64 -1 change"});
	});

	it("turns every held note and marks them turned, so none deletes on its release", _ {
		Leaves l{false};
		(void)l.session.press(EditPress{.x = 3, .y = 1, .row = kNoteRow, .pos = 48, .delete_on_release = true});
		(void)l.session.press(EditPress{.x = 9, .y = 4, .row = kRow, .pos = 144, .delete_on_release = true});
		bindings::adjust(nodes::note_velocity, l.ctx, 1);
		expect(l.last()).to_equal(std::string{"change_notes VELOCITY 1.2@48 1.3@144 +1 change"});
		expect(l.session.count()).to_equal(size_t{2});
		for (const auto& press : l.session.presses()) {
			if (press.has_value()) {
				expect(press->delete_on_release).to_be_false();
			}
		}
	});
});

describe note_nodes_guards("scenes::menu note editor/note-row editor: the two guards", $ {
	it("permitted_note refuses and raises \"Select Note\" with no note target, or none with a note on it", _ {
		select_language();
		deluge::ui::scenes::spec::PopupCapture popups;
		{
			Leaves l{false};
			expect(nodes::note_velocity.bind.permitted(l.ctx)).to_be_false();
			expect(popups.seen()).to_equal(std::vector<std::string>{"popup: Select Note"});
			popups.clear();
		}
		{
			Leaves l;
			l.edits.probabilities.clear(); // the pad is held where there is no note
			expect(nodes::note_velocity.bind.permitted(l.ctx)).to_be_false();
			expect(popups.seen()).to_equal(std::vector<std::string>{"popup: Select Note"});
			popups.clear();
		}
		Leaves l;
		expect(nodes::note_velocity.bind.permitted(l.ctx)).to_be_true();
		expect(popups.seen()).to_equal(std::vector<std::string>{}); // no popup on success
	});

	it("permitted_row refuses and raises \"Select Row\" while not auditioning", _ {
		select_language();
		deluge::ui::scenes::spec::PopupCapture popups;
		{
			Leaves l{true, std::nullopt};
			expect(nodes::note_row_probability.bind.permitted(l.ctx)).to_be_false();
			expect(popups.seen()).to_equal(std::vector<std::string>{"popup: Select Row"});
			popups.clear();
		}
		Leaves l;
		expect(nodes::note_row_probability.bind.permitted(l.ctx)).to_be_true();
		expect(popups.seen()).to_equal(std::vector<std::string>{});
	});

	it("carries exactly the right guard on every note-editor and note-row-editor leaf, and none on "
	   "the step toggles", _ {
		// The exact function, not merely non-null: a leaf gated on the wrong family's guard would
		// still pass a `!= nullptr` check.
		expect(address_of(nodes::note_velocity.bind.permitted)).to_equal(address_of(&nodes::permitted_note));
		expect(address_of(nodes::note_editor_probability.bind.permitted)).to_equal(address_of(&nodes::permitted_note));
		expect(address_of(nodes::note_iterance.bind.permitted)).to_equal(address_of(&nodes::permitted_note));
		expect(address_of(nodes::note_fill.bind.permitted)).to_equal(address_of(&nodes::permitted_note));
		expect(address_of(nodes::note_iterance_divisor.bind.permitted)).to_equal(address_of(&nodes::permitted_note));
		expect(address_of(nodes::note_row_probability.bind.permitted)).to_equal(address_of(&nodes::permitted_row));
		expect(address_of(nodes::note_row_iterance.bind.permitted)).to_equal(address_of(&nodes::permitted_row));
		expect(address_of(nodes::note_row_fill.bind.permitted)).to_equal(address_of(&nodes::permitted_row));
		expect(address_of(nodes::note_row_iterance_divisor.bind.permitted)).to_equal(address_of(&nodes::permitted_row));

		expect(nodes::note_iterance_step_1.bind.permitted).to_be_null();
		expect(nodes::note_iterance_step_8.bind.permitted).to_be_null();
		expect(nodes::note_row_iterance_step_1.bind.permitted).to_be_null();
		expect(nodes::note_row_iterance_step_8.bind.permitted).to_be_null();
	});
});

describe note_nodes_value_text("scenes::menu note editor/note-row editor: value_text", $ {
	it("spells probability with the latching mask, column vs notification", _ {
		menu::MenuContext ctx{};
		const auto fn = nodes::note_editor_probability.bind.value_text;

		// 15 <= deluge::project::kProbabilityValueCount (20): not latching, shown = 15 * 5 = 75.
		expect(value_text_string(fn, ctx, 15, ValueTextUse::Column)).to_equal(std::string{"75%"});
		expect(value_text_string(fn, ctx, 15, ValueTextUse::Notification)).to_equal(std::string{"75%"});

		// 25 > deluge::project::kProbabilityValueCount (20): latching, masked to 25 & 127 = 25, shown = 125.
		expect(value_text_string(fn, ctx, 25, ValueTextUse::Column)).to_equal(std::string{"125L"});
		expect(value_text_string(fn, ctx, 25, ValueTextUse::Notification)).to_equal(std::string{"125% ltch"});
	});

	it("spells iterance's OFF and CUSTOM literals, and the preset's own label otherwise", _ {
		menu::MenuContext ctx{};
		const auto fn = nodes::note_iterance.bind.value_text;

		expect(value_text_string(fn, ctx, 0, ValueTextUse::Column)).to_equal(std::string{"OFF"});
		expect(value_text_string(fn, ctx, deluge::project::kCustomIterancePreset, ValueTextUse::Notification))
		    .to_equal(std::string{"CUSTOM"});

		// Preset 3 is `Iterance{2, 0b1}` (after FIRST and LAST): legacy's `"%d:%d"` and `"%d of %d"` give "1:2" and
		// "1 of 2"; the first preset takes the short label in the column and the long one elsewhere.
		expect(value_text_string(fn, ctx, 3, ValueTextUse::Column)).to_equal(std::string{"1:2"});
		expect(value_text_string(fn, ctx, 3, ValueTextUse::Notification)).to_equal(std::string{"1 of 2"});
		expect(value_text_string(fn, ctx, deluge::project::kIterancePresetFirst, ValueTextUse::Column))
		    .to_equal(std::string{"1ST"});
		expect(value_text_string(fn, ctx, deluge::project::kIterancePresetFirst, ValueTextUse::Notification))
		    .to_equal(std::string{"FIRST"});
	});

	it("spells fill's column pair and notification triple, striking NOT_FILL only in the column", _ {
		menu::MenuContext ctx{};
		const auto fn = nodes::note_fill.bind.value_text;
		char buffer[32];

		ValueText off_col = fn(ctx, std::to_underlying(deluge::project::FillMode::OFF), ValueTextUse::Column, std::span<char>(buffer, sizeof(buffer)));
		expect(std::string(buffer, off_col.length)).to_equal(std::string{"OFF"});
		expect(off_col.strikethrough).to_be_false();

		ValueText notfill_col =
		    fn(ctx, std::to_underlying(deluge::project::FillMode::NOT_FILL), ValueTextUse::Column, std::span<char>(buffer, sizeof(buffer)));
		expect(std::string(buffer, notfill_col.length)).to_equal(std::string{"FILL"});
		expect(notfill_col.strikethrough).to_be_true();

		ValueText fill_col = fn(ctx, std::to_underlying(deluge::project::FillMode::FILL), ValueTextUse::Column, std::span<char>(buffer, sizeof(buffer)));
		expect(std::string(buffer, fill_col.length)).to_equal(std::string{"FILL"});
		expect(fill_col.strikethrough).to_be_false();

		expect(value_text_string(fn, ctx, std::to_underlying(deluge::project::FillMode::OFF), ValueTextUse::Notification)).to_equal(std::string{"OFF"});
		expect(value_text_string(fn, ctx, std::to_underlying(deluge::project::FillMode::NOT_FILL), ValueTextUse::Notification))
		    .to_equal(std::string{"NOT FILL"});
		expect(value_text_string(fn, ctx, std::to_underlying(deluge::project::FillMode::FILL), ValueTextUse::Notification)).to_equal(std::string{"FILL"});
	});

	it("gives note_row's probability/iterance/fill the identical value_text hooks", _ {
		expect(address_of(nodes::note_row_probability.bind.value_text))
		    .to_equal(address_of(nodes::note_editor_probability.bind.value_text));
		expect(address_of(nodes::note_row_iterance.bind.value_text))
		    .to_equal(address_of(nodes::note_iterance.bind.value_text));
		expect(address_of(nodes::note_row_fill.bind.value_text)).to_equal(address_of(nodes::note_fill.bind.value_text));
	});
});

describe note_nodes_custom_iterance("scenes::menu note editor/note-row editor: custom iterance", $ {
	it("reads the divisor clamped 1..8, converting OFF to 1of1 first", _ {
		Leaves l;
		const menu::MenuContext& ctx = l.ctx;

		l.note_iterance(Iterance{5, 0b10101});
		expect(bindings::read(nodes::note_iterance_divisor, ctx)).to_equal(int32_t(5));

		l.note_iterance(project::kIteranceOff); // OFF -> 1of1 -> divisor 1
		expect(bindings::read(nodes::note_iterance_divisor, ctx)).to_equal(int32_t(1));
	});

	it("writes the divisor with legacy's own mask, converting OFF to 1of1 first", _ {
		Leaves l;
		const menu::MenuContext& ctx = l.ctx;

		// divisor 5, steps 0b10101 (bits 0, 2, 4). Narrowing to divisor 3 masks to bits 0..2: 0b101.
		l.note_iterance(Iterance{5, 0b10101});
		bindings::write(nodes::note_iterance_divisor, ctx, 3);
		expect(l.last()).to_equal(std::string{"change_notes ITERANCE 1.2@48 =3/5 change"});

		// OFF -> 1of1 (divisor 1, steps 0b1) before the mask is computed.
		l.note_iterance(project::kIteranceOff);
		bindings::write(nodes::note_iterance_divisor, ctx, 1);
		expect(l.last()).to_equal(std::string{"change_notes ITERANCE 1.2@48 =1/1 change"});
	});

	it("reads each step's bit, converting OFF to 1of1 first", _ {
		Leaves l;
		const menu::MenuContext& ctx = l.ctx;

		l.note_iterance(Iterance{5, 0b10101}); // bits 0, 2, 4 set
		expect(bindings::read(nodes::note_iterance_step_1, ctx)).to_equal(int32_t(1)); // index 0
		expect(bindings::read(nodes::note_iterance_step_2, ctx)).to_equal(int32_t(0)); // index 1
		expect(bindings::read(nodes::note_iterance_step_3, ctx)).to_equal(int32_t(1)); // index 2

		l.note_iterance(project::kIteranceOff); // OFF -> 1of1: divisor 1, step bit 0 only
		expect(bindings::read(nodes::note_iterance_step_1, ctx)).to_equal(int32_t(1));
	});

	it("writes each step's bit with an OR or an AND-NOT, keeping the current divisor", _ {
		Leaves l;
		const menu::MenuContext& ctx = l.ctx;

		// divisor 5, steps 0b10101; index 1 (bit 2) is currently clear -- set it.
		l.note_iterance(Iterance{5, 0b10101});
		bindings::write(nodes::note_iterance_step_2, ctx, 1);
		expect(l.last()).to_equal(std::string{"change_notes ITERANCE 1.2@48 =5/23 change"});

		// Same starting value; index 0 (bit 1) is currently set -- clear it.
		l.note_iterance(Iterance{5, 0b10101});
		bindings::write(nodes::note_iterance_step_1, ctx, 0);
		expect(l.last()).to_equal(std::string{"change_notes ITERANCE 1.2@48 =5/20 change"});
	});

	it("shows a step relevant only under the divisor, or index 0 while iterance is off", _ {
		Leaves l;
		const menu::MenuContext& ctx = l.ctx;

		l.note_iterance(Iterance{3, 0b101}); // divisor 3
		expect(nodes::note_iterance_step_1.relevant(ctx)).to_be_true();  // index 0: 3 > 0
		expect(nodes::note_iterance_step_2.relevant(ctx)).to_be_true();  // index 1: 3 > 1
		expect(nodes::note_iterance_step_3.relevant(ctx)).to_be_true();  // index 2: 3 > 2
		expect(nodes::note_iterance_step_4.relevant(ctx)).to_be_false(); // index 3: 3 > 3 is false

		l.note_iterance(project::kIteranceOff); // OFF, unconverted for this test
		expect(nodes::note_iterance_step_1.relevant(ctx)).to_be_true();  // index 0, OFF
		expect(nodes::note_iterance_step_2.relevant(ctx)).to_be_false(); // index 1, OFF
	});

	it("mirrors every one of the above on the selected row", _ {
		Leaves l{true, project::RowAddress{kRow}, NoteSurface::MENU_NOTE_ROW};
		const menu::MenuContext& ctx = l.ctx;

		l.row_iterance(Iterance{4, 0b1010});
		expect(bindings::read(nodes::note_row_iterance_divisor, ctx)).to_equal(int32_t(4));
		expect(bindings::read(nodes::note_row_iterance_step_2, ctx)).to_equal(int32_t(1)); // bit 1 set
		expect(bindings::read(nodes::note_row_iterance_step_1, ctx)).to_equal(int32_t(0)); // bit 0 clear

		bindings::write(nodes::note_row_iterance_divisor, ctx, 2);
		expect(l.last()).to_equal(std::string{"change_row ITERANCE 1.3 =2/2 change"});

		bindings::write(nodes::note_row_iterance_step_1, ctx, 1);
		expect(l.last()).to_equal(std::string{"change_row ITERANCE 1.3 =4/11 change"});

		// Beyond the OFF case: an ordinary divisor, same as the note family's own check above.
		l.row_iterance(Iterance{3, 0b101}); // divisor 3
		expect(nodes::note_row_iterance_step_1.relevant(ctx)).to_be_true();  // index 0: 3 > 0
		expect(nodes::note_row_iterance_step_3.relevant(ctx)).to_be_true();  // index 2: 3 > 2
		expect(nodes::note_row_iterance_step_4.relevant(ctx)).to_be_false(); // index 3: 3 > 3 is false

		l.row_iterance(project::kIteranceOff);
		expect(nodes::note_row_iterance_step_1.relevant(ctx)).to_be_true();
		expect(nodes::note_row_iterance_step_2.relevant(ctx)).to_be_false();
	});

	it("returns false for every step with a port but nothing selected, both families", _ {
		// Main's own no-note (`note::IteranceStepToggle::isRelevant` in
		// `origin/main:src/deluge/gui/menu_item/note/iterance_step_toggle.h`) / no-row
		// (`note_row::IteranceStepToggle::isRelevant` in
		// `origin/main:src/deluge/gui/menu_item/note_row/iterance_step_toggle.h`) arm: with nothing selected every step
		// is not relevant, not just index 0's "OFF, divisor 0" case (an OFF iterance is indistinguishable, on its own,
		// from "no note"/"no row", so index 0 would read as relevant).
		Leaves l{false, std::nullopt};

		expect(nodes::note_iterance_step_1.relevant(l.ctx)).to_be_false();
		expect(nodes::note_iterance_step_2.relevant(l.ctx)).to_be_false();
		expect(nodes::note_row_iterance_step_1.relevant(l.ctx)).to_be_false();
		expect(nodes::note_row_iterance_step_2.relevant(l.ctx)).to_be_false();
	});
});

describe note_nodes_no_port("scenes::menu note editor/note-row editor: no port at all", $ {
	it("answers false/nullptr rather than crashing, for relevant and select_chain", _ {
		// The whole-tree sweeps this guards against: `tables_2_spec.cpp`'s/`tables_3_spec.cpp`'s
		// own `EmptySubmenu`/`DuplicateName` checks and its "never lets a select_chain hook name a
		// node outside its own chain_targets" sweep (`tables_3_spec.cpp`) call these hooks
		// over the whole tree, including this one, with contexts that carry no note port and no session.
		menu::MenuContext ctx{};
		menu::MenuState state{};

		expect(nodes::note_iterance_step_1.relevant(ctx)).to_be_false();
		expect(nodes::note_row_iterance_step_1.relevant(ctx)).to_be_false();
		expect(nodes::note_iterance.select_chain(ctx, state)).to_be_null();
		expect(nodes::note_row_iterance.select_chain(ctx, state)).to_be_null();
	});
	it("reads zero and refuses every edit on the note leaves", _ {
		// A context with no note port and no session: every read answers as if nothing were selected and both guards
		// refuse. The iterance label needs neither.
		select_language();
		menu::MenuContext ctx{};
		deluge::ui::scenes::spec::PopupCapture popups;

		expect(nodes::get_note_velocity(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_probability(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_iterance(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_fill(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_row_probability(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_row_iterance(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_row_fill(ctx)).to_equal(int32_t(0));

		expect(nodes::note_velocity.bind.permitted(ctx)).to_be_false();
		expect(popups.seen()).to_equal(std::vector<std::string>{"popup: Select Note"});
		popups.clear();
		expect(nodes::note_row_probability.bind.permitted(ctx)).to_be_false();
		expect(popups.seen()).to_equal(std::vector<std::string>{"popup: Select Row"});
		expect(value_text_string(nodes::note_iterance.bind.value_text, ctx, 3, ValueTextUse::Column))
		    .to_equal(std::string{"1:2"});
	});
	// Each write below goes nowhere without a port, and the value it would change reads the same.
	it("leaves the note velocity as it was on a turn", _ {
		menu::MenuContext ctx{};
		nodes::adjust_note_velocity(ctx, 1);
		expect(nodes::get_note_velocity(ctx)).to_equal(int32_t(0));
	});
	it("leaves the note probability as it was on a turn", _ {
		menu::MenuContext ctx{};
		nodes::adjust_note_probability(ctx, 1);
		expect(nodes::get_note_probability(ctx)).to_equal(int32_t(0));
	});
	it("leaves the note iterance, its divisor and its steps as they were on a turn or a set", _ {
		menu::MenuContext ctx{};
		const int32_t divisor = nodes::get_note_iterance_divisor(ctx);
		const int32_t step = nodes::get_note_iterance_step_1(ctx);
		nodes::adjust_note_iterance(ctx, 1);
		nodes::set_note_iterance_divisor(ctx, 2);
		nodes::set_note_iterance_step_1(ctx, 1 - step);
		expect(nodes::get_note_iterance(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_iterance_divisor(ctx)).to_equal(divisor);
		expect(nodes::get_note_iterance_step_1(ctx)).to_equal(step);
	});
	it("leaves the note fill as it was on a turn", _ {
		menu::MenuContext ctx{};
		nodes::adjust_note_fill(ctx, 1);
		expect(nodes::get_note_fill(ctx)).to_equal(int32_t(0));
	});
	it("leaves the row probability as it was on a turn", _ {
		menu::MenuContext ctx{};
		nodes::adjust_note_row_probability(ctx, 1);
		expect(nodes::get_note_row_probability(ctx)).to_equal(int32_t(0));
	});
	it("leaves the row iterance, its divisor and its steps as they were on a turn or a set", _ {
		menu::MenuContext ctx{};
		const int32_t divisor = nodes::get_note_row_iterance_divisor(ctx);
		const int32_t step = nodes::get_note_row_iterance_step_1(ctx);
		nodes::adjust_note_row_iterance(ctx, 1);
		nodes::set_note_row_iterance_divisor(ctx, 2);
		nodes::set_note_row_iterance_step_1(ctx, 1 - step);
		expect(nodes::get_note_row_iterance(ctx)).to_equal(int32_t(0));
		expect(nodes::get_note_row_iterance_divisor(ctx)).to_equal(divisor);
		expect(nodes::get_note_row_iterance_step_1(ctx)).to_equal(step);
	});
	it("leaves the row fill as it was on a turn", _ {
		menu::MenuContext ctx{};
		nodes::adjust_note_row_fill(ctx, 1);
		expect(nodes::get_note_row_fill(ctx)).to_equal(int32_t(0));
	});
});

describe note_nodes_select_chain("scenes::menu note editor/note-row editor: the iterance chain", $ {
	it("chains to the custom-iterance root only on deluge::project::kCustomIterancePreset", _ {
		Leaves l;
		const menu::MenuContext& ctx = l.ctx;
		menu::MenuState state{};

		l.note_iterance(Iterance{2, 0b1}); // preset 3, not CUSTOM
		expect(nodes::note_iterance.select_chain(ctx, state)).to_be_null();

		l.note_iterance(Iterance{1, 1}); // maps to CUSTOM
		expect(nodes::note_iterance.select_chain(ctx, state)).to_equal(&nodes::note_custom_iterance_root);

		l.row_iterance(Iterance{2, 0b1});
		expect(nodes::note_row_iterance.select_chain(ctx, state)).to_be_null();

		l.row_iterance(Iterance{1, 1});
		expect(nodes::note_row_iterance.select_chain(ctx, state)).to_equal(&nodes::note_row_custom_iterance_root);
	});

	it("lists exactly its one chain target, matched with its own hook", _ {
		expect(nodes::note_iterance.chain_targets.size()).to_equal(size_t(1));
		expect(nodes::note_iterance.chain_targets[0]).to_equal(&nodes::note_custom_iterance_root);
		expect(nodes::note_row_iterance.chain_targets.size()).to_equal(size_t(1));
		expect(nodes::note_row_iterance.chain_targets[0]).to_equal(&nodes::note_row_custom_iterance_root);
	});
});

describe note_nodes_shape("scenes::menu note editor/note-row editor: shape, as main's note editors have it", $ {
	it("gives note_editor_root main's four children, in the horizontal menu itself", _ {
		expect(nodes::note_editor_root.children.size()).to_equal(size_t(4));
		expect(nodes::note_editor_root.layout).to_equal(menu::Layout::Horizontal);
	});

	it("gives note_row_editor_root main's four children, sequence direction first", _ {
		expect(nodes::note_row_editor_root.children.size()).to_equal(size_t(4));
		expect(nodes::note_row_editor_root.children[0]).to_equal(&nodes::sequence_direction);
		expect(nodes::note_row_editor_root.layout).to_equal(menu::Layout::Horizontal);
	});

	it("gives note_custom_iterance_root main's nine children (divisor + 8 steps)", _ {
		expect(nodes::note_custom_iterance_root.children.size()).to_equal(size_t(9));
		expect(nodes::note_custom_iterance_root.layout).to_equal(menu::Layout::Vertical);
	});

	it("gives note_row_custom_iterance_root main's nine children (divisor + 8 steps)", _ {
		expect(nodes::note_row_custom_iterance_root.children.size()).to_equal(size_t(9));
		expect(nodes::note_row_custom_iterance_root.layout).to_equal(menu::Layout::Vertical);
	});

	it("lists both editor roots in kAllRootArray right after multi_range", _ {
		const auto at = std::ranges::find(nodes::kAllRoots, &nodes::multi_range);
		expect(nodes::kAllRoots).to_contain(&nodes::multi_range);
		to_be_at_least(expect(std::distance(at, nodes::kAllRoots.end())), 3);
		expect(*(at + 1)).to_equal(&nodes::note_editor_root);
		expect(*(at + 2)).to_equal(&nodes::note_row_editor_root);
	});

	it("does not add either custom-iterance root to kAllRootArray -- chain_targets only", _ {
		for (const Node* root : nodes::kAllRoots) {
			expect(root).not_().to_equal(&nodes::note_custom_iterance_root);
			expect(root).not_().to_equal(&nodes::note_row_custom_iterance_root);
		}
	});
});

describe note_nodes_validation("scenes::menu note editor/note-row editor: validate_tree", $ {
	it("reports nothing about any node this file declares", _ {
		select_language();
		// A real context, the way `tables_2_spec.cpp`'s own whole-tree `validate_tree` calls do
		// (`fixture().ctx`), rather than an empty span -- so the `EmptySubmenu`/`DuplicateName`
		// sweeps actually call `relevant()` on these nodes instead of skipping relevance filtering
		// entirely. Over a recording port and a session holding a note and an audition, so the two custom-iterance
		// roots' `EmptySubmenu` check finds a visible step (each family's step toggles are relevant only with
		// something to edit).
		Leaves l;
		spec::SongFixture song = spec::make_synth_song();
		menu::MenuContext ctx =
		    spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false, false);
		ctx.ports.note_edits = l.ctx.ports.note_edits;
		ctx.ports.note_session = l.ctx.ports.note_session;
		const menu::MenuContext contexts[] = {ctx};
		const auto issues = menu::validate_tree(nodes::kAllRoots, contexts, nodes::kRangeSpecificNodes,
		                                        nodes::kHalfPrecisionNodes, menu::ValidateOptions{});
		const std::set<const Node*> ours = {
		    &nodes::note_editor_root,
		    &nodes::note_velocity,
		    &nodes::note_editor_probability,
		    &nodes::note_iterance,
		    &nodes::note_fill,
		    &nodes::note_custom_iterance_root,
		    &nodes::note_iterance_divisor,
		    &nodes::note_iterance_step_1,
		    &nodes::note_iterance_step_2,
		    &nodes::note_iterance_step_3,
		    &nodes::note_iterance_step_4,
		    &nodes::note_iterance_step_5,
		    &nodes::note_iterance_step_6,
		    &nodes::note_iterance_step_7,
		    &nodes::note_iterance_step_8,
		    &nodes::note_row_editor_root,
		    &nodes::note_row_probability,
		    &nodes::note_row_iterance,
		    &nodes::note_row_fill,
		    &nodes::note_row_custom_iterance_root,
		    &nodes::note_row_iterance_divisor,
		    &nodes::note_row_iterance_step_1,
		    &nodes::note_row_iterance_step_2,
		    &nodes::note_row_iterance_step_3,
		    &nodes::note_row_iterance_step_4,
		    &nodes::note_row_iterance_step_5,
		    &nodes::note_row_iterance_step_6,
		    &nodes::note_row_iterance_step_7,
		    &nodes::note_row_iterance_step_8,
		};
		expect(ours.size()).to_equal(size_t(29));

		size_t ours_issues = 0;
		for (const menu::Issue& i : issues) {
			if (ours.contains(i.node)) {
				ours_issues++;
			}
		}
		expect(ours_issues).to_equal(size_t(0));
	});
});
// clang-format on

DELUGE_SPEC(note_nodes_spec, note_nodes_port, note_nodes_guards, note_nodes_value_text, note_nodes_custom_iterance,
            note_nodes_no_port, note_nodes_select_chain, note_nodes_shape, note_nodes_validation)
