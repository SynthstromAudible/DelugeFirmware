/// @file
/// @brief The host's velocity editor ports (`bind::VelocityFacts`, `bind::VelocityEdits`) on the rig's songs: the
///        squares a row shows, each square's highest velocity, and the writes `main`'s note editor makes, as its rules
///        give them (a velocity set outright, a blurred square scaled so its highest takes the pad's velocity, a ramp
///        scaling each square to its step), each hold one undo step.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "support/automation_rig.h"
#include "support/note_edit_rig.h"
#include "support/root_input.h"

#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "gui/ui/shell_host/velocity_edits.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "ui/scenes/services/auditions.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/audition_voices.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace am = deluge::ui::test::automation;
namespace ne = deluge::ui::test::note_edit;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
using deluge::ui::scenes::automation::VelocityRamp;

namespace {

using K = am::SongKind;

/// @brief The rig's song with the automation view as the root, which the undo log gates its steps on.
struct OnView {
	am::Rig rig;
	explicit OnView(K k) : rig(k) { setRootUILowLevel(&automationView); }
};

project::ClipAddress current_clip() {
	return project::ClipAddress{.clip_id = currentSong->getCurrentClip()->id()};
}

/// @brief Pad row @p y's squares on the current clip.
bind::VelocityRow squares_on(uint8_t y) {
	const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
	return facts.row_squares(facts.row_at(current_clip(), y), am::clip_window());
}

/// @brief Each column's highest velocity on pad row @p y, 0 for an empty square.
std::vector<int> highest_on(uint8_t y) {
	std::vector<int> out;
	for (const bind::VelocitySquare& square : squares_on(y).squares) {
		out.push_back(square.highest);
	}
	return out;
}

/// @brief The view zoomed out by @p factor: the first row's notes at squares 2 and 3 share one square.
void zoom_out(uint32_t factor) {
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] *= factor;
}

/// @brief The columns of pad row @p y that hold a note's head.
std::vector<int> heads_on(uint8_t y) {
	std::vector<int> out;
	const bind::VelocityRow row = squares_on(y);
	for (size_t x = 0; x < row.squares.size(); ++x) {
		if (row.squares[x].kind == bind::SquareKind::Head) {
			out.push_back(static_cast<int>(x));
		}
	}
	return out;
}

/// @brief The note-row address pad row @p y shows on the current clip.
project::NoteRowAddress named_row(uint8_t y) {
	const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
	return std::get<project::NoteRowAddress>(facts.row_at(current_clip(), y));
}

/// @brief A note on the kit's row @p row (from the bottom) at square @p x, at @p velocity.
void add_kit_note(size_t row, int32_t x, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	ModelStackWithNoteRow* const on = getCurrentInstrumentClip()->getNoteRowOnScreen(ne::kKitRows[row], stack);
	ne::detail::add_note(on, x, velocity);
}

/// @brief The fold step over column @p x at the clip's navigation.
bind::FoldStep fold_step(uint8_t x) {
	const bind::FoldLayout layout =
	    deluge::gui::shell_host::velocity_facts().fold_layout(current_clip(), am::clip_window());
	return {.clip = current_clip(), .pos = layout.starts[x], .end = layout.starts[x + 1]};
}

/// @brief Every bar of the current clip's fold, in the order the facts hand them.
struct Bars final : bind::FoldBars {
	void add(const bind::FoldBar& bar) override { all.push_back(bar); }
	std::vector<bind::FoldBar> all;
};

} // namespace

// clang-format off
describe velocity_edits("velocity editor ports", ${
	it("reads a melodic row's heads, their velocities and the empty squares", _ {
		OnView rig{K::SYNTH};
		const bind::VelocityRow row = squares_on(ne::kNoteRows[0]);
		for (const int x : {2, 3, 14}) {
			expect(std::to_underlying(row.squares[x].kind)).to_equal(std::to_underlying(bind::SquareKind::Head), std::format("square {} a head", x));
			expect(static_cast<int>(row.squares[x].highest)).to_equal(60);
			expect(row.squares[x].notes.length).to_equal(0u);
		}
		expect(std::to_underlying(row.squares[0].kind)).to_equal(std::to_underlying(bind::SquareKind::None), "square 0 empty");
		expect(static_cast<int>(row.squares[0].highest)).to_equal(0);
		expect(row.past_end[15]).to_be_false("the clip reaches the last column");
	});

	it("reads a blurred square's highest velocity, not its mean", _ {
		OnView rig{K::SYNTH};
		const bind::VelocityRow before = squares_on(ne::kNoteRows[0]);
		expect(deluge::gui::shell_host::velocity_edits().set(before.squares[3].notes, 30)).to_have_value();
		deluge::gui::shell_host::velocity_edits().end_step();
		zoom_out(2);
		const bind::VelocityRow row = squares_on(ne::kNoteRows[0]);
		expect(std::to_underlying(row.squares[1].kind)).to_equal(std::to_underlying(bind::SquareKind::Blurred), "the two notes share square 1");
		expect(static_cast<int>(row.squares[1].highest)).to_equal(60);
		expect(row.squares[1].notes.length).to_equal(row.squares[1].width);
	});

	it("sets a note's velocity outright as one undo step", _ {
		OnView rig{K::SYNTH};
		const bind::VelocityRow row = squares_on(ne::kNoteRows[0]);
		const int32_t steps = ne::undo_steps();
		expect(deluge::gui::shell_host::velocity_edits().set(row.squares[2].notes, 110)).to_have_value();
		deluge::gui::shell_host::velocity_edits().end_step();
		expect(highest_on(ne::kNoteRows[0])[2]).to_equal(110);
		expect(highest_on(ne::kNoteRows[0])[3]).to_equal(60);
		expect(ne::undo_steps()).to_equal(steps + 1);
	});

	it("scales a blurred square so its highest takes the velocity, its ratios kept", _ {
		OnView rig{K::SYNTH};
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		(void)edits.set(squares_on(ne::kNoteRows[0]).squares[3].notes, 30);
		edits.end_step();
		zoom_out(2);
		const std::optional<uint8_t> mean = edits.scale(squares_on(ne::kNoteRows[0]).squares[1].notes, 120)
		                                         .transform([](const bind::ScaledVelocity& v) { return v.mean; });
		edits.end_step();
		expect(mean).to_equal(std::optional<uint8_t>{90});
		currentSong->persistentView.xZoom[NAVIGATION_CLIP] /= 2;
		const std::vector<int> after = highest_on(ne::kNoteRows[0]);
		expect(after[2]).to_equal(120);
		expect(after[3]).to_equal(60);
	});

	it("ramps the head squares between two columns from the held column's highest to the pad's", _ {
		OnView rig{K::SYNTH};
		const bind::VelocityRow row = squares_on(ne::kNoteRows[0]);
		const VelocityRamp ramp{2, 20, 14, 110};
		std::vector<bind::ScaledSquare> steps;
		for (const int x : {2, 3, 14}) {
			steps.push_back({.square = row.squares[x].notes});
		}
		for (size_t i = 0; i < steps.size(); ++i) {
			steps[i].highest = ramp.at(i, steps.size());
		}
		const int32_t undo = ne::undo_steps();
		deluge::gui::shell_host::velocity_edits().ramp(steps);
		deluge::gui::shell_host::velocity_edits().end_step();
		const std::vector<int> after = highest_on(ne::kNoteRows[0]);
		expect(after[2]).to_equal(20);
		expect(after[3]).to_equal(65);
		expect(after[14]).to_equal(110);
		expect(ne::undo_steps()).to_equal(undo + 1);
	});

	it("names a kit row by its drum and a melodic row by its note", _ {
		{
			OnView rig{K::KIT};
			const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
			const project::RowAddress row = facts.row_at(current_clip(), ne::kKitRows[0]);
			expect(std::holds_alternative<project::NoteRowAddress>(row)).to_be_true("a kit row is a row");
			expect(facts.row_name(current_clip(), row)).not_().to_equal(std::string{"(Select Drum)"});
			expect(std::to_underlying(squares_on(ne::kKitRows[0]).squares[2].kind)).to_equal(std::to_underlying(bind::SquareKind::Head), "its note");
			expect(facts.row_name(current_clip(), std::nullopt)).to_equal(std::string{"(Select Drum)"});
		}
		{
			OnView rig{K::SYNTH};
			const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
			expect(facts.row_name(current_clip(), std::nullopt)).to_equal(std::string{"(Select Note)"});
			expect(static_cast<int>(facts.default_velocity(current_clip())))
			    .to_equal(static_cast<int>(static_cast<Instrument*>(currentSong->getCurrentClip()->output)->defaultVelocity));
		}
	});

	it("sets, scales and ramps a kit row's notes, each one undo step", _ {
		OnView rig{K::KIT};
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		const uint8_t y = ne::kKitRows[0];
		const std::vector<int> heads = heads_on(y);
		expect(heads.size()).to_be_greater_than(0u);
		const int x = heads.front();
		int32_t undo = ne::undo_steps();
		const bind::SeenVelocity seen = edits.set(squares_on(y).squares[x].notes, 110).value_or(std::nullopt);
		expect(seen).to_have_value("the velocity set, to show");
		if (seen.has_value()) {
			expect(static_cast<int>(std::get<uint8_t>(*seen))).to_equal(110);
		}
		edits.end_step();
		expect(highest_on(y)[x]).to_equal(110);
		expect(ne::undo_steps()).to_equal(undo + 1);
		undo = ne::undo_steps();
		expect(edits.scale(squares_on(y).squares[x].notes, 40)
		           .transform([](const bind::ScaledVelocity& v) { return v.mean; }))
		    .to_equal(std::optional<uint8_t>{40});
		edits.end_step();
		expect(highest_on(y)[x]).to_equal(40);
		expect(ne::undo_steps()).to_equal(undo + 1);
		undo = ne::undo_steps();
		const bind::ScaledSquare one{.square = squares_on(y).squares[x].notes, .highest = 90};
		edits.ramp(std::span{&one, 1});
		edits.end_step();
		expect(highest_on(y)[x]).to_equal(90);
		expect(ne::undo_steps()).to_equal(undo + 1);
	});

	it("clears a row's notes as one undo step, melodic and kit", _ {
		for (const K k : {K::SYNTH, K::KIT}) {
			OnView rig{k};
			const uint8_t y = k == K::KIT ? ne::kKitRows[0] : ne::kNoteRows[0];
			expect(heads_on(y).size()).to_be_greater_than(0u);
			const int32_t undo = ne::undo_steps();
			deluge::gui::shell_host::velocity_edits().clear_row(named_row(y));
			deluge::gui::shell_host::velocity_edits().end_step();
			expect(heads_on(y).size()).to_equal(0u, "no notes left");
			expect(ne::undo_steps()).to_equal(undo + 1);
		}
	});

	// The square that ends the row: its span stops at the row's loop, and a scale over it reads no note past it.
	it("scales the square that ends the row, reading nothing past the row's end", _ {
		OnView rig{K::SYNTH};
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		zoom_out(2);
		const bind::VelocityRow row = squares_on(ne::kNoteRows[0]);
		int last = -1;
		for (size_t x = 0; x < row.squares.size(); ++x) {
			if (row.squares[x].kind != bind::SquareKind::None) {
				last = static_cast<int>(x);
			}
		}
		expect(last).to_be_greater_than(0);
		const bind::VelocitySquare& end = row.squares[last];
		const auto loop = static_cast<uint32_t>(currentSong->getCurrentClip()->loopLength());
		expect(end.start + end.width).to_be_less_than(loop + 1);
		expect(edits.scale(end.notes, 100).has_value()).to_be_true();
		edits.end_step();
		expect(highest_on(ne::kNoteRows[0])[last]).to_equal(100);
		expect(highest_on(ne::kNoteRows[0])[1]).to_equal(60);
	});

	// ---- The velocity fold's reads and writes: every row of the clip at once. ----

	it("lays the fold's columns out at the clip's navigation, each spanning to the next's start", _ {
		OnView rig{K::KIT};
		const bind::FoldLayout layout =
		    deluge::gui::shell_host::velocity_facts().fold_layout(current_clip(), am::clip_window());
		expect(layout.starts[0]).to_equal(0u);
		for (size_t x = 0; x < bind::kVelocityColumns; ++x) {
			expect(layout.starts[x + 1]).to_be_greater_than(layout.starts[x]);
			expect(layout.past_end[x]).to_be_false(std::format("column {} inside the clip", x));
		}
		zoom_out(4);
		const bind::FoldLayout wide =
		    deluge::gui::shell_host::velocity_facts().fold_layout(current_clip(), am::clip_window());
		expect(wide.past_end[15]).to_be_true("zoomed out, the last column lies past the clip's end");
	});

	// The scene owns the columns: a window the view never zoomed to lays them out, whatever the view shows.
	it("lays the velocity columns out over the window it is given, not over the clip view's own", _ {
		OnView rig{K::KIT};
		bind::LaneWindow window = am::clip_window();
		window.x_zoom *= 2;
		window.x_scroll = static_cast<int32_t>(window.x_zoom);
		const bind::FoldLayout layout = deluge::gui::shell_host::velocity_facts().fold_layout(current_clip(), window);
		expect(layout.starts[0]).to_equal(window.x_zoom);
		expect(layout.starts[3]).to_equal(window.x_zoom * 4);
		const bind::VelocityFacts& facts = deluge::gui::shell_host::velocity_facts();
		const bind::VelocityRow row = facts.row_squares(facts.row_at(current_clip(), 0), window);
		expect(row.squares[3].start).to_equal(window.x_zoom * 4);
		expect(row.squares[3].width).to_equal(window.x_zoom);
	});

	// Each row with notes hands its squares in row order, coloured by its index in a kit.
	it("hands every row's bars with their kind, highest velocity and row colour", _ {
		OnView rig{K::KIT};
		Bars bars;
		deluge::gui::shell_host::velocity_facts().fold_bars(current_clip(), bars);
		const auto bar_at = [&](uint8_t x, uint8_t highest) {
			return std::ranges::find_if(bars.all, [&](const bind::FoldBar& b) { return b.x == x && b.highest == highest; });
		};
		const auto row0 = bar_at(2, 60);
		const auto row1 = bar_at(5, 80);
		const auto row2 = bar_at(9, 100);
		const auto found = [&](auto at) { return at != bars.all.end(); };
		expect(found(row0)).to_be_true("the first row's bar");
		expect(found(row1)).to_be_true("the second row's bar");
		expect(found(row2)).to_be_true("the third row's bar");
		if (found(row0) && found(row1) && found(row2)) {
			expect(std::to_underlying(row0->kind)).to_equal(std::to_underlying(bind::SquareKind::Head));
			// The clip view's colour: the row's index, the clip's offset and the row's own.
			InstrumentClip* clip = getCurrentInstrumentClip();
			const auto hue = [&](size_t r) {
				int32_t index = 0;
				NoteRow* row = clip->getNoteRowOnScreen(ne::kKitRows[r], currentSong, &index);
				return index + clip->colourOffset() + row->getColourOffset(clip);
			};
			expect(row0->hue_index).to_equal(hue(0), "the first row by its index");
			expect(row1->hue_index).to_equal(hue(1));
			expect(row2->hue_index).to_equal(hue(2));
			expect(row1 - row0).to_be_greater_than(std::ptrdiff_t{0}, "the second row after the first");
			expect(row2 - row1).to_be_greater_than(std::ptrdiff_t{0}, "the third after the second");
		}
		expect(std::ranges::count_if(bars.all, [](const bind::FoldBar& b) { return b.x == 0; })).to_equal(std::ptrdiff_t{0}, "no bar on an empty square");
	});

	// One ratio over every row: the column's highest note (80) takes the velocity, the other keeps its ratio.
	it("scales a fold step's notes in every row by one ratio, as one undo step", _ {
		OnView rig{K::KIT};
		add_kit_note(1, 2, 80);
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		const int32_t undo = ne::undo_steps();
		edits.scale_step(fold_step(2), 110);
		edits.end_step();
		expect(highest_on(ne::kKitRows[0])[2]).to_equal(83, "60 * 110 / 80 = 82.5, rounded");
		expect(highest_on(ne::kKitRows[1])[2]).to_equal(110);
		expect(highest_on(ne::kKitRows[0])[3]).to_equal(60, "the next step untouched");
		expect(ne::undo_steps()).to_equal(undo + 1);
	});

	it("ramps the fold's steps, each by its own ratio, as one undo step", _ {
		OnView rig{K::KIT};
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		const std::array steps{bind::ScaledStep{.step = fold_step(2), .highest = 30},
		                       bind::ScaledStep{.step = fold_step(5), .highest = 70},
		                       bind::ScaledStep{.step = fold_step(9), .highest = 110}};
		const int32_t undo = ne::undo_steps();
		edits.ramp_steps(steps);
		edits.end_step();
		expect(highest_on(ne::kKitRows[0])[2]).to_equal(30);
		expect(highest_on(ne::kKitRows[1])[5]).to_equal(70);
		expect(highest_on(ne::kKitRows[2])[9]).to_equal(110);
		expect(ne::undo_steps()).to_equal(undo + 1);
	});

	it("nudges every note of a fold step, clamped, and gives the highest after", _ {
		OnView rig{K::KIT};
		add_kit_note(1, 2, 80);
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		expect(edits.nudge_step(fold_step(2), 5)).to_equal(std::optional<uint8_t>{85});
		expect(highest_on(ne::kKitRows[0])[2]).to_equal(65);
		expect(edits.nudge_step(fold_step(2), 100)).to_equal(std::optional<uint8_t>{127});
		expect(highest_on(ne::kKitRows[0])[2]).to_equal(127, "clamped");
		expect(edits.nudge_step(fold_step(0), 5)).to_equal(std::optional<uint8_t>{}, "no note on the step");
		edits.end_step();
	});

	// Wrap editing over half the clip: the step's note at 60 and its copy a half later, edited apart to 40, each move
	// by the offset from its own velocity, as `main`'s adjust does.
	it("nudges a wrap-edit copy by the offset from its own velocity", _ {
		OnView rig{K::KIT};
		InstrumentClip* clip = getCurrentInstrumentClip();
		const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		const int32_t half = clip->loopLength() / 2;
		const int32_t copy_pos = (2 * zoom) + half;
		add_kit_note(0, (copy_pos / zoom), 40);
		clip->wrapEditing = true;
		clip->wrapEditLevel = half;
		NoteRow* row = clip->getNoteRowOnScreen(ne::kKitRows[0], currentSong);
		const auto velocity_at = [&](int32_t pos) {
			const auto note = row->write_notes().find_key(pos);
			return note != row->write_notes().end() ? static_cast<int32_t>(note->velocity) : -1;
		};
		expect(velocity_at(copy_pos)).to_equal(40, "the copy edited apart");
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		expect(edits.nudge_step(fold_step(2), 5)).to_equal(std::optional<uint8_t>{65});
		edits.end_step();
		clip->wrapEditing = false;
		expect(velocity_at(2 * zoom)).to_equal(65);
		expect(velocity_at(copy_pos)).to_equal(45, "the copy keeps its difference");
	});

	// A row whose own loop ends before the step does not reach it: its note there is left alone.
	it("leaves a row whose loop ends before the step alone, in a scale and a nudge", _ {
		OnView rig{K::KIT};
		const bind::FoldStep step = fold_step(14);
		getCurrentInstrumentClip()->getNoteRowOnScreen(ne::kKitRows[0], currentSong)->setLoopLengthIfIndependent(
		    static_cast<int32_t>(step.pos));
		bind::VelocityEdits& edits = deluge::gui::shell_host::velocity_edits();
		edits.scale_step(step, 120);
		expect(edits.nudge_step(step, 5)).to_equal(std::optional<uint8_t>{});
		edits.end_step();
		getCurrentInstrumentClip()->getNoteRowOnScreen(ne::kKitRows[0], currentSong)->setLoopLengthIfIndependent(0);
		expect(highest_on(ne::kKitRows[0])[14]).to_equal(60);
	});

	it("forgets the square a press read once its slot is let go", _ {
		OnView rig{K::SYNTH};
		namespace note_edit = deluge::gui::ui::note_edit;
		const uint8_t y = ne::kNoteRows[0];
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const std::optional<uint8_t> slot = note_edit::press({.x = 3, .y = y});
		expect(slot.has_value()).to_equal(true);
		deluge::gui::shell_host::read_press_squares(*clip->getNoteRowOnScreen(y, currentSong), clip->loopLength(), y);
		expect(deluge::gui::shell_host::press_square(*slot).has_note).to_equal(true);
		(void)note_edit::release(*slot);
		deluge::gui::shell_host::note_holds().release(y, true);
		expect(deluge::gui::shell_host::press_square(*slot)).to_equal(deluge::gui::shell_host::PressSquare{});
	});

	// A pad strikes at 255, the instrument's default; the audition sounds that default, not a fixed velocity.
	it("auditions a row at the instrument's default velocity for a default strike", _ {
		OnView rig{K::SYNTH};
		auto* instrument = static_cast<Instrument*>(currentSong->getCurrentClip()->output);
		instrument->setDefaultVelocity(100);
		const uint8_t y = ne::kNoteRows[0];
		deluge::ui::scenes::services::Auditions auditions = deluge::gui::shell_host::auditions();
		(void)auditions.press({.clip = current_clip(), .y = y, .on = true});
		expect(deluge::gui::ui::shared_note_edit_session().row_velocity(y)).to_equal(std::optional<uint8_t>{100});
		(void)auditions.press({.clip = current_clip(), .y = y});
	});

	// The song recording: a row's audition is recorded into the clip, its note-on at the strike, its note-off ending it.
	it("records an audition into the clip while the song records, synth and kit", _ {
		for (const K kind : {K::SYNTH, K::KIT}) {
			OnView rig{kind};
			InstrumentClip* clip = getCurrentInstrumentClip();
			clip->armedForRecording = true;
			const uint8_t y = kind == K::KIT ? ne::kKitRows[0] : ne::kNoteRows[0];
			const NoteRow* before = clip->getNoteRowOnScreen(y, currentSong);
			const auto had = before != nullptr ? std::ssize(before->notes()) : 0;
			playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
			playbackHandler.recording = RecordingMode::NORMAL;
			const bool recording = playbackHandler.shouldRecordNotesNow();
			deluge::ui::test::root_input::open();
			(void)deluge::ui::test::root_input::pad(kDisplayWidth + 1, y, 90);
			(void)deluge::ui::test::root_input::pad(kDisplayWidth + 1, y, 0);
			playbackHandler.recording = RecordingMode::OFF;
			playbackHandler.playbackState = 0;
			expect(recording).to_be_true("the song records notes");
			const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
			expect(row).not_().to_be_null("the row is there");
			if (row != nullptr) {
				expect(std::ssize(row->notes())).to_equal(had + 1);
				const bool struck = std::ranges::any_of(row->notes(), [](const Note& n) { return n.velocity == 90; });
				expect(struck).to_be_true("a note at the strike");
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(velocity_edits_spec, velocity_edits)
