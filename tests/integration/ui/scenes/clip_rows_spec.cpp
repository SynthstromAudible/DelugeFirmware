/// @file
/// @brief `bind::ClipRowFacts`: the squares read as a press reads them, the rows moved by scroll, the screen and drum
///        names read as the clip, and nothing answered for a clip the song does not hold.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/timeline/timeline.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.clip_transition;

using deluge::ui::gfx::Color;

namespace ne = deluge::ui::test::note_edit;
namespace ic = deluge::ui::test::instrument_clip;
namespace cn = deluge::ui::test::clip_note;
namespace diff = deluge::ui::test::differential;
namespace bind = deluge::ui::scenes::bind;
namespace widgets = deluge::ui::widgets::grid;
namespace project = deluge::project;

namespace {

/// @brief Notes on @p clip's lowest row that exercise each way a column is decided: one starting inside a square, one
///        whose tail runs over several, one past the window's start, one wrapping round the loop's end, and two in one
///        square.
void add_varied_notes(InstrumentClip& clip) {
	if (clip.noteRows.empty()) {
		return;
	}
	const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	const int32_t loop = clip.loopLength();
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	NoteRow& row = clip.noteRows[0];
	ModelStackWithNoteRow* with_row = stack->addNoteRow(clip.getNoteRowId(&row, 0), &row);
	const auto add = [&](int32_t pos, int32_t length, int32_t velocity, int32_t fill) {
		if (pos < 0 || pos >= loop) {
			return;
		}
		(void)row.attemptNoteAdd(pos, length, velocity, project::kProbabilityValueCount, project::Iterance{}, fill,
		                         with_row);
	};
	add(zoom + zoom / 3, zoom, 90, std::to_underlying(project::FillMode::OFF));
	add(5 * zoom, 4 * zoom, 30, std::to_underlying(project::FillMode::FILL));
	add(12 * zoom + zoom / 4, zoom / 4, 120, std::to_underlying(project::FillMode::NOT_FILL));
	add(12 * zoom + zoom / 2, zoom / 4, 50, std::to_underlying(project::FillMode::OFF));
	add(loop - zoom / 2, 2 * zoom, 70, std::to_underlying(project::FillMode::OFF));
}

constexpr int32_t kMainCols = 16;

const bind::ClipRowFacts& facts() {
	return *deluge::gui::shell_host::host_ports().clip_rows;
}

InstrumentClip& current_clip() {
	return *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
}

project::ClipAddress address_of(InstrumentClip& clip) {
	return {.clip_id = clip.id()};
}

Color rgb(bind::PadColour c) {
	return Color{c.r, c.g, c.b};
}

} // namespace

// clang-format off
describe clip_rows("ui/scenes/bind ClipRowFacts", $ {
	it("reads a row's squares as a press reads them", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::KIT, false);
		cn::LiveSide live{rig};
		live.enter();
		InstrumentClip& clip = current_clip();
		add_varied_notes(clip);
		const bind::SquareEdges edges = deluge::gui::shell_host::song_clip_timeline().square_edges();
		const auto rows = facts().rows_on_screen(address_of(clip), clip.yScroll);
		expect(rows[0].has_value()).to_equal(true);
		const auto& row = std::get<project::NoteRowAddress>(rows[0]->row);
		const auto squares = facts().squares(row, edges);
		NoteRow& note_row = clip.noteRows[0];
		int32_t with_notes = 0;
		for (int32_t x = 0; x < kMainCols; ++x) {
			SquareInfo info;
			note_row.getSquareInfo(x, clip.loopLength(), edges, info);
			expect(static_cast<int32_t>(squares[x].notes)).to_equal(info.numNotes);
			if (info.numNotes != 0) {
				++with_notes;
				expect(squares[x].first_pos).to_equal(static_cast<uint32_t>(info.firstNote->pos));
				expect(squares[x].first_length).to_equal(static_cast<uint32_t>(info.firstNote->length));
				expect(static_cast<int32_t>(squares[x].velocity)).to_equal(info.averageVelocity);
				expect(squares[x].tail).to_equal(info.squareType == SQUARE_NOTE_TAIL);
			}
		}
		expect(with_notes).to_be_greater_than(2);
	});

	it("moves the rows by one pad row for one step of scroll, and none past a kit's ends", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::KIT_SIXTEEN_ROWS, false);
		cn::LiveSide live{rig};
		live.enter();
		InstrumentClip& clip = current_clip();
		const auto at = facts().rows_on_screen(address_of(clip), 0);
		const auto up = facts().rows_on_screen(address_of(clip), 1);
		for (int32_t y = 0; y + 1 < kDisplayHeight; ++y) {
			expect(up[y].has_value()).to_equal(true, "row " + std::to_string(y));
			expect(static_cast<int32_t>(up[y]->note)).to_equal(static_cast<int32_t>(at[y + 1]->note));
			expect(rgb(up[y]->colour)).to_equal(rgb(at[y + 1]->colour));
		}
		const auto below = facts().rows_on_screen(address_of(clip), -3);
		expect(below[2].has_value()).to_equal(false);
		expect(below[3].has_value()).to_equal(true);
		expect(static_cast<int32_t>(below[3]->note)).to_equal(static_cast<int32_t>(at[0]->note));
		const auto above = facts().rows_on_screen(address_of(clip), ic::kSixteenRows - 2);
		expect(above[1].has_value()).to_equal(true);
		expect(above[2].has_value()).to_equal(false);
	});

	it("gives a melodic pitch with no row its pitch, and a kit row its drum's name", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SYNTH, false);
		cn::LiveSide live{rig};
		live.enter();
		InstrumentClip& synth = current_clip();
		const auto rows = facts().rows_on_screen(address_of(synth), synth.yScroll);
		int32_t pitches = 0;
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			expect(rows[y].has_value()).to_equal(true);
			const int32_t note = synth.getYNoteFromYDisplay(y, currentSong);
			expect(static_cast<int32_t>(rows[y]->note)).to_equal(note);
			if (const auto* pitch = std::get_if<project::PitchRow>(&rows[y]->row)) {
				++pitches;
				expect(static_cast<int32_t>(pitch->pitch)).to_equal(note);
				expect(synth.getNoteRowForYNote(note)).to_be_null();
			}
		}
		expect(pitches).to_be_greater_than(0);
		const auto screen = facts().screen(address_of(synth));
		expect(screen.has_value()).to_equal(true);
		expect(screen->kit).to_equal(false);
		expect(screen->y_scroll).to_equal(synth.yScroll);
		expect(screen->loop_length).to_equal(static_cast<uint32_t>(synth.loopLength()));

		ne::Rig kit_rig{ne::SongKind::SYNTH};
		ic::configure(kit_rig, ic::SongKind::KIT, false);
		cn::LiveSide kit_live{kit_rig};
		kit_live.enter();
		InstrumentClip& kit = current_clip();
		const auto kit_rows = facts().rows_on_screen(address_of(kit), kit.yScroll);
		expect(kit_rows[0].has_value()).to_equal(true);
		const auto& row = std::get<project::NoteRowAddress>(kit_rows[0]->row);
		expect(facts().drum_name(row).value_or("")).to_equal(kit.noteRows[0].drum->getDrumName());
		expect(facts().screen(address_of(kit))->kit).to_equal(true);
		expect(facts().row_live_pos(row).has_value()).to_equal(false, "stopped");
	});

	it("answers nothing for a clip the song does not hold", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SYNTH, false);
		cn::LiveSide live{rig};
		live.enter();
		const project::ClipAddress gone{.clip_id = 0xFFFFFFF0U};
		for (const auto& row : facts().rows_on_screen(gone, 0)) {
			expect(row.has_value()).to_equal(false);
		}
		expect(facts().screen(gone).has_value()).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(clip_rows_spec, clip_rows)
