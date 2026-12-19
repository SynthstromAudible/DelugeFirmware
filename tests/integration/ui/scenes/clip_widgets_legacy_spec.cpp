/// @file
/// @brief The accidental-row and row-blink widgets against the legacy view's frozen images: on the scale-mode clip with
///        an accidental, `AccidentalRows::render` over the in-scale row's `renderRow` equals `clip_row` plus
///        `accidental_row` over the same notes, and the audition pad under `blinkSelectedNoteRow` equals `row_blink`
///        on both phases.
///
/// The widgets' inputs are built from the song here, square by square, so the legacy images are the goldens: frozen
/// under `tests/golden/ui/instrument_clip_oracle/clip_widgets_legacy_spec.tsv` (`support/legacy_answers.h`).

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "support/clip_note_rig.h"
#include "support/legacy_answers.h"
#include "support/note_edit_rig.h"
#include "support/printers/color_printer.h"
#include "support/scale_presets.h"
#include "ui/widgets/grid/accidental_rows.h"
#include "ui/widgets/grid/row_blink.h"
#include "ui/widgets/grid/rows.h"
#include "unit/ui/widgets/support/frames.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"

import deluge.music.western;

#include "cppspec.hpp"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace widgets = deluge::ui::widgets::grid;
namespace note_edit = deluge::gui::ui::note_edit;
using deluge::ui::test::GridRig;

namespace {

constexpr Color kRowColour{200, 40, 120};
constexpr int32_t kMainCols = 16;

/// @brief One more note on @p pitch's row: @p squares squares long from tick @p pos.
void add_note_at(InstrumentClip* clip, int32_t pitch, int32_t pos, int32_t length, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	ModelStackWithNoteRow* row = clip->getOrCreateNoteRowForYNote(pitch, stack);
	(void)row->getNoteRow()->attemptNoteAdd(pos, length, velocity, deluge::project::kProbabilityValueCount,
	                                        deluge::project::Iterance{},
	                                        std::to_underlying(deluge::project::FillMode::OFF), row);
}

/// @brief A row's notes windowed into columns, as the view's zoom and scroll show them.
std::vector<widgets::NoteCell> cells_of(NoteRow& row, int32_t x_scroll, int32_t zoom, bool tails) {
	std::vector<widgets::NoteCell> cells;
	for (const Note& note : row.notes) {
		const int32_t offset = note.pos - x_scroll;
		const int32_t col = offset / zoom;
		if (offset < 0 || col >= kMainCols) {
			continue;
		}
		const int32_t end_col = (offset + note.length + zoom - 1) / zoom;
		cells.push_back({.start_col = static_cast<int16_t>(col),
		                 .len_cols = static_cast<uint8_t>(end_col - col),
		                 .velocity = note.velocity,
		                 .starts_within = offset % zoom != 0,
		                 .tail = tails});
	}
	return cells;
}

/// @brief The spec's frozen answers of the legacy instrument clip view (`support/legacy_answers.h`).
deluge::ui::scenes::spec::LegacyAnswers& legacy() {
	return deluge::ui::scenes::spec::LegacyAnswers::named("clip_widgets_legacy_spec");
}

/// @brief A pad row of legacy's, main pads and sidebar.
using LegacyRow = std::array<Color, kDisplayWidth + kSideBarWidth>;

/// @brief Legacy's frozen pad row for (@p path, @p question).
LegacyRow legacy_row(std::string_view path, std::string_view question) {
	using deluge::ui::scenes::spec::LegacyAnswers;
	LegacyRow row{};
	LegacyAnswers::colours_parse(legacy().answer(path, question), row);
	return row;
}

/// @brief The pitches drawn on the in-scale row at @p y of the current clip, as the port's row facts give them.
std::optional<deluge::music::western::PitchRange> hidden_on(InstrumentClip* clip, int32_t y) {
	const auto rows = deluge::gui::shell_host::host_ports().clip_rows->rows_on_screen(
	    deluge::project::ClipAddress{.clip_id = clip->id()}, clip->yScroll);
	return rows[y] ? rows[y]->hidden : std::nullopt;
}

/// @brief What one row's comparison found: the main pads the widgets painted differently from legacy's image, and
///        whether any pad was painted by a hidden note.
struct Comparison {
	int32_t mismatches = 0;
	bool washed = false;
	int32_t hidden_rows = 0;
};

/// @brief Legacy's frozen image of row @p y (the in-scale row's `renderRow`, then `AccidentalRows::render`) against
///        `clip_row` plus `accidental_row` over the same notes, built from the song here.
Comparison compare_row(std::string_view example, InstrumentClip* clip, int32_t y) {
	const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	const int32_t x_scroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	Comparison out;
	NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	const auto hidden = hidden_on(clip, y);
	if (row == nullptr || !hidden) {
		out.mismatches = -1;
		return out;
	}

	const LegacyRow legacy = legacy_row(std::format("{} y={}", example, y), "row with accidentals");

	GridRig r;
	const std::vector<widgets::NoteCell> own = cells_of(*row, x_scroll, zoom, true);
	(void)widgets::clip_row(r.frame, 0,
	                        {.colour = kRowColour,
	                         .tail_colour = kRowColour.for_tail(),
	                         .blur_colour = kRowColour.for_blur(),
	                         .notes = own});
	std::bitset<16> own_cols;
	for (int32_t x = 0; x < kMainCols; x++) {
		own_cols.set(static_cast<size_t>(x), r.grid.at(x, 0) != Color{});
	}
	// One span per hidden pitch's row, lowest pitch first, as legacy walks them.
	std::vector<std::vector<widgets::NoteCell>> cells;
	for (int32_t pitch = hidden->first; pitch <= hidden->last; pitch++) {
		if (NoteRow* h = clip->getNoteRowForYNote(pitch); h != nullptr && !h->notes.empty()) {
			cells.push_back(cells_of(*h, x_scroll, zoom, true));
		}
	}
	std::vector<std::span<const widgets::NoteCell>> rows(cells.begin(), cells.end());
	out.hidden_rows = static_cast<int32_t>(rows.size());
	widgets::accidental_row(r.frame, 0, {.colour = kRowColour, .tails = true, .rows = rows, .own = own_cols});
	for (int32_t x = 0; x < kMainCols; x++) {
		if (r.grid.at(x, 0) != legacy[x]) {
			out.mismatches++;
		}
		out.washed = out.washed || (!own_cols.test(static_cast<size_t>(x)) && legacy[x] != Color{});
	}
	return out;
}

/// @brief The scale-mode rows' pad rows: the first on the key's root and the first not.
std::pair<int32_t, int32_t> root_and_other_rows(InstrumentClip* clip) {
	const int32_t root = currentSong->project.scale.key.root;
	int32_t on_root = -1;
	int32_t off_root = -1;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		const int32_t offset = clip->getYNoteFromYDisplay(y, currentSong) - root;
		const bool is_root = ((offset % 12) + 12) % 12 == 0;
		int32_t& slot = is_root ? on_root : off_root;
		if (slot < 0) {
			slot = y;
		}
	}
	return {on_root, off_root};
}

} // namespace

// clang-format off
describe clip_widgets_legacy("ui::widgets::grid::accidental_row and row_blink against the legacy clip view", $ {
	it("draws the in-scale row and its accidentals as AccidentalRows::render does", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::prepare_scale_synth();
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		const int32_t accidental_pitch = clip->noteRows[0].y() + 1;
		// A note several squares long over the in-scale row's own notes, and one starting inside a square.
		add_note_at(clip, accidental_pitch, 2 * zoom, 3 * zoom, 110);
		add_note_at(clip, accidental_pitch, 10 * zoom + zoom / 2, zoom, 70);
		const Comparison c = compare_row("one hidden pitch", clip, cn::rows_of(cn::SongKind::SCALE_SYNTH).r0);
		expect(c.hidden_rows).to_equal(1);
		expect(c.mismatches).to_equal(0);
		expect(c.washed).to_equal(true);
	});

	it("keeps each column with the first hidden row to claim it, across two hidden pitches", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::prepare_scale_synth();
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		// The minor pentatonic hides two pitches between its first and second degrees.
		expect(currentSong->setScale(deluge::test::preset("pentatonicMinor")).has_value()).to_equal(true);
		const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		int32_t y = -1;
		std::optional<deluge::music::western::PitchRange> hidden;
		for (int32_t row_y = 0; row_y < kDisplayHeight && y < 0; row_y++) {
			hidden = hidden_on(clip, row_y);
			if (hidden && hidden->last > hidden->first) {
				y = row_y;
			}
		}
		expect(y).to_be_greater_than(-1);
		// The lower pitch's note runs over squares 4..7; the upper pitch's starts in square 6 and square 11.
		add_note_at(clip, hidden->first, 4 * zoom, 4 * zoom, 100);
		add_note_at(clip, hidden->last, 6 * zoom, 2 * zoom, 60);
		add_note_at(clip, hidden->last, 11 * zoom, zoom, 60);
		const Comparison c = compare_row("two hidden pitches", clip, y);
		expect(c.hidden_rows).to_equal(2);
		expect(c.mismatches).to_equal(0);
		expect(c.washed).to_equal(true);
	});

	it("blinks the edited row's audition square over its normal drawing, as blinkSelectedNoteRow does", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::prepare_scale_synth();
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		note_edit::take(note_edit::Surface::CLIP_GRID);
		note_edit::take(note_edit::Surface::MENU_NOTE_ROW);
		const auto [on_root, off_root] = root_and_other_rows(clip);
		expect(on_root).to_be_greater_than(-1);
		expect(off_root).to_be_greater_than(-1);
		for (const int32_t y : {on_root, off_root}) {
			const int32_t pitch = clip->getYNoteFromYDisplay(y, currentSong);
			note_edit::select_row(static_cast<uint8_t>(y), deluge::project::ClipId{}, std::nullopt,
			                      static_cast<int16_t>(pitch));
			NoteRow* note_row = clip->getNoteRowOnScreen(y, currentSong);
			const Color colour = clip->getMainColourFromY(pitch, note_row != nullptr ? note_row->getColourOffset(clip) : 0);
			note_edit::start_blink();
			const std::string path = std::format("row {}", y == on_root ? "on the root" : "off the root");
			const LegacyRow normal = legacy_row(path, "audition square");
			for (const bool on : {true, false}) {
				if (note_edit::flash_on() != on) {
					note_edit::toggle_flash();
				}
				const LegacyRow image =
				    legacy_row(path, std::format("audition square, blink {}", on ? "on" : "off"));
				GridRig r;
				(void)r.frame.pad(kDisplayWidth + 1, 0, normal[kDisplayWidth + 1]);
				widgets::row_blink(r.frame, kDisplayWidth + 1, 0, colour, on);
				expect(r.grid.at(kDisplayWidth + 1, 0)).to_equal(image[kDisplayWidth + 1]);
				expect(r.grid.at(kDisplayWidth, 0)).to_equal(Color{});
			}
			note_edit::stop_blink();
		}
		note_edit::give_up(note_edit::Surface::MENU_NOTE_ROW);
		note_edit::give_up(note_edit::Surface::CLIP_GRID);
	});

	it("asked every frozen answer of legacy's", _ {
		expect(legacy().finish()).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(clip_widgets_legacy_spec, clip_widgets_legacy)
