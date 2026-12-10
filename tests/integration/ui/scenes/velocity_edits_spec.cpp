/// @file
/// @brief The host's velocity editor ports (`bind::VelocityFacts`, `bind::VelocityEdits`) on the rig's songs: the
///        squares a row shows, each square's highest velocity, and the writes `main`'s note editor makes, as its rules
///        give them (a velocity set outright, a blurred square scaled so its highest takes the pad's velocity, a ramp
///        scaling each square to its step), each hold one undo step.

#include "support/automation_rig.h"
#include "support/note_edit_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include "cppspec.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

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
	return facts.row_squares(facts.row_at(current_clip(), y));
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
		expect(deluge::gui::shell_host::velocity_edits().set(before.squares[3].notes, 30)).to_be_true();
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
		expect(deluge::gui::shell_host::velocity_edits().set(row.squares[2].notes, 110)).to_be_true();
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
		const std::optional<uint8_t> mean = edits.scale(squares_on(ne::kNoteRows[0]).squares[1].notes, 120);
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
		expect(edits.set(squares_on(y).squares[x].notes, 110)).to_be_true();
		edits.end_step();
		expect(highest_on(y)[x]).to_equal(110);
		expect(ne::undo_steps()).to_equal(undo + 1);
		undo = ne::undo_steps();
		expect(edits.scale(squares_on(y).squares[x].notes, 40)).to_equal(std::optional<uint8_t>{40});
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

	// A pad strikes at 255, the instrument's default; the audition sounds that default, not a fixed velocity.
	it("auditions a row at the instrument's default velocity for a default strike", _ {
		OnView rig{K::SYNTH};
		auto* instrument = static_cast<Instrument*>(currentSong->getCurrentClip()->output);
		instrument->setDefaultVelocity(100);
		const uint8_t y = ne::kNoteRows[0];
		bind::NoteHolds& holds = deluge::gui::shell_host::note_holds();
		(void)holds.audition({.clip = current_clip(), .y = y, .velocity = 255});
		expect(deluge::gui::ui::shared_note_edit_session().row_velocity(y)).to_equal(std::optional<uint8_t>{100});
		(void)holds.audition({.clip = current_clip(), .y = y, .velocity = 0});
	});
});
// clang-format on

DELUGE_SPEC(velocity_edits_spec, velocity_edits)
