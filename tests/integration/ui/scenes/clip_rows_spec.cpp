/// @file
/// @brief `bind::ClipRowFacts` against the legacy instrument clip view: the main pads painted from the port's rows and
///        cells (`clip_row`, then `accidental_row` on a scale-mode row) equal `renderMainPads`'s image at every song,
///        zoom and scroll tried; the squares equal `getSquareInfo`'s; the rows, screen and drum names read as the clip.

#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/widgets/grid/accidental_rows.h"
#include "ui/widgets/grid/rows.h"

#include "cppspec.hpp"

#include <array>
#include <bitset>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "support/spec_main.h"

namespace ne = deluge::ui::test::note_edit;
namespace ic = deluge::ui::test::instrument_clip;
namespace bind = deluge::ui::scenes::bind;
namespace widgets = deluge::ui::widgets::grid;
namespace project = deluge::project;
using deluge::ui::test::GridRig;

namespace {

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

RGB rgb(bind::PadColour c) {
	return RGB{c.r, c.g, c.b};
}

widgets::NoteFill fill_of(project::FillMode fill) {
	switch (fill) {
	case project::FillMode::FILL:
		return widgets::NoteFill::Fill;
	case project::FillMode::NOT_FILL:
		return widgets::NoteFill::NotFill;
	default:
		return widgets::NoteFill::Off;
	}
}

/// @brief The port's cells for @p row as the grid widgets take them.
std::vector<widgets::NoteCell> note_cells(const project::NoteRowAddress& row, const bind::SquareEdges& edges,
                                          bool tails) {
	std::vector<widgets::NoteCell> out;
	for (const bind::RowCell& c : facts().row_cells(row, edges)) {
		out.push_back({.start_col = c.start_col,
		               .len_cols = c.len_cols,
		               .velocity = c.velocity,
		               .starts_within = c.starts_within,
		               .tail = tails,
		               .fill = fill_of(c.fill),
		               .non_default_params = c.non_default});
	}
	return out;
}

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

/// @brief The main pads the port's facts paint differently from the legacy view's own image, at the song's current
///        zoom and scroll.
int32_t pad_mismatches(std::string& where) {
	InstrumentClip& clip = current_clip();
	instrumentClipView.recalculateColours();
	RGB legacy[kDisplayHeight][kDisplayWidth + kSideBarWidth] = {};
	uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth] = {};
	(void)instrumentClipView.renderMainPads(0xFFFFFFFF, legacy, occupancy, false);

	const bind::SquareEdges edges = deluge::gui::shell_host::song_clip_timeline().square_edges();
	const auto rows = facts().rows_on_screen(address_of(clip), clip.yScroll);
	GridRig r;
	int32_t mismatches = 0;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		const std::optional<bind::RowFact>& fact = rows[y];
		std::vector<widgets::NoteCell> own;
		if (fact) {
			if (const auto* named = std::get_if<project::NoteRowAddress>(&fact->row)) {
				own = note_cells(*named, edges, fact->tails);
			}
		}
		const RGB colour = fact ? rgb(fact->colour) : RGB{};
		(void)widgets::clip_row(r.frame, y,
		                        {.colour = colour,
		                         .tail_colour = fact ? rgb(fact->tail) : RGB{},
		                         .blur_colour = fact ? rgb(fact->blur) : RGB{},
		                         .notes = own,
		                         .fill_mode_active = currentSong->isFillModeActive()});
		if (fact && fact->hidden) {
			std::bitset<16> own_cols;
			for (int32_t x = 0; x < kMainCols; ++x) {
				own_cols.set(static_cast<size_t>(x), r.grid.at(x, y) != RGB{});
			}
			std::vector<std::vector<widgets::NoteCell>> cells;
			for (const project::NoteRowAddress& hidden : fact->hidden_rows) {
				cells.push_back(note_cells(hidden, edges, fact->tails));
			}
			const std::vector<std::span<const widgets::NoteCell>> spans(cells.begin(), cells.end());
			widgets::accidental_row(r.frame, y,
			                        {.colour = colour, .tails = fact->tails, .rows = spans, .own = own_cols});
		}
		for (int32_t x = 0; x < kMainCols; ++x) {
			if (r.grid.at(x, y) != legacy[y][x]) {
				if (mismatches == 0) {
					where = "row " + std::to_string(y) + " col " + std::to_string(x);
				}
				++mismatches;
			}
		}
	}
	return mismatches;
}

/// @brief One zoom and scroll to compare at, relative to the song's own zoom.
struct Window {
	int32_t zoom_shift; ///< the zoom doubled this many times (negative halves it)
	int32_t scroll_squares;
	bool triplets;
};

constexpr std::array kWindows{
    Window{.zoom_shift = 0, .scroll_squares = 0, .triplets = false},
    Window{.zoom_shift = -1, .scroll_squares = 0, .triplets = false},
    Window{.zoom_shift = 1, .scroll_squares = 0, .triplets = false},
    Window{.zoom_shift = 0, .scroll_squares = 3, .triplets = false},
    Window{.zoom_shift = 0, .scroll_squares = 0, .triplets = true},
};

constexpr std::array kSongs{ic::SongKind::SYNTH, ic::SongKind::KIT, ic::SongKind::MIDI, ic::SongKind::SCALE_ACCIDENTALS,
                            ic::SongKind::KIT_SIXTEEN_ROWS};

} // namespace

// clang-format off
describe clip_rows("ui/scenes/bind ClipRowFacts", $ {
	it("paints every main pad as the legacy clip view does, at each song, zoom and scroll", _ {
		for (const ic::SongKind kind : kSongs) {
			for (const Window& w : kWindows) {
				ne::Rig rig{ne::SongKind::SYNTH};
				ic::configure(rig, kind, false);
				ic::LegacySide legacy{rig};
				legacy.enter();
				const int32_t base = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
				add_varied_notes(current_clip());
				const int32_t zoom = w.zoom_shift < 0 ? base >> -w.zoom_shift : base << w.zoom_shift;
				currentSong->persistentView.xZoom[NAVIGATION_CLIP] = zoom;
				currentSong->persistentView.xScroll[NAVIGATION_CLIP] = w.scroll_squares * zoom;
				currentSong->persistentView.tripletsOn = w.triplets;
				std::string where;
				const int32_t mismatches = pad_mismatches(where);
				expect(mismatches).to_equal(0, "song " + std::to_string(static_cast<int32_t>(kind)) + " zoom shift "
				                                   + std::to_string(w.zoom_shift) + " scroll "
				                                   + std::to_string(w.scroll_squares) + " triplets "
				                                   + std::to_string(w.triplets) + ": first at " + where);
				currentSong->persistentView.tripletsOn = false;
			}
		}
	});

	it("reads a row's squares as a press reads them", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::KIT, false);
		ic::LegacySide legacy{rig};
		legacy.enter();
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
		ic::LegacySide legacy{rig};
		legacy.enter();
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
		ic::LegacySide legacy{rig};
		legacy.enter();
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
		ic::LegacySide kit_legacy{kit_rig};
		kit_legacy.enter();
		InstrumentClip& kit = current_clip();
		const auto kit_rows = facts().rows_on_screen(address_of(kit), kit.yScroll);
		expect(kit_rows[0].has_value()).to_equal(true);
		const auto& row = std::get<project::NoteRowAddress>(kit_rows[0]->row);
		expect(facts().drum_name(row).value_or("")).to_equal(kit.noteRows[0].drum->getDrumName());
		expect(facts().screen(address_of(kit))->kit).to_equal(true);
		expect(facts().row_live_pos(row).has_value()).to_equal(false, "stopped");
	});

	it("draws the transition image as the legacy view draws its pads, sidebar and off-screen rows", _ {
		for (const auto& [kind, y_scroll] : {std::pair{ic::SongKind::SYNTH, -1}, std::pair{ic::SongKind::KIT, -1},
		                                     std::pair{ic::SongKind::KIT_SIXTEEN_ROWS, 4},
		                                     std::pair{ic::SongKind::SCALE_ACCIDENTALS, -1}}) {
			ne::Rig rig{ne::SongKind::SYNTH};
			ic::configure(rig, kind, false);
			ic::LegacySide legacy{rig};
			legacy.enter();
			InstrumentClip& clip = current_clip();
			add_varied_notes(clip);
			if (y_scroll >= 0) {
				clip.yScroll = y_scroll;
			}
			auto& scene = deluge::ui::scenes::instrument_clip::instrument_clip_scene();
			bind::Ports ports = deluge::gui::shell_host::host_ports();
			scene.set_ports(&ports);
			scene.reset();
			scene.open(address_of(clip), &currentSong->project);
			const auto image = scene.transition_image(address_of(clip), true, true);
			scene.reset();
			scene.set_ports(nullptr);
			for (auto& row : PadLEDs::imageStore) {
				std::ranges::fill(row, RGB{});
			}
			instrumentClipView.recalculateColours();
			(void)instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
			                                        false);
			(void)instrumentClipView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1],
			                                       &PadLEDs::occupancyMaskStore[1]);
			instrumentClipView.fillOffScreenImageStores();
			int32_t mismatches = 0;
			std::string first;
			for (size_t y = 0; y < image.size(); ++y) {
				for (size_t x = 0; x < image[y].size(); ++x) {
					const RGB want = PadLEDs::imageStore[y][x];
					const RGB got = image[y][x];
					if (want.r != got.r || want.g != got.g || want.b != got.b) {
						if (mismatches++ == 0) {
							first = std::format("row {} col {}: legacy {},{},{} scene {},{},{}", y, x, want.r, want.g,
							                    want.b, got.r, got.g, got.b);
						}
					}
				}
			}
			expect(mismatches).to_equal(0, std::format("song {}: first at {}", static_cast<int32_t>(kind), first));
		}
	});

	it("answers nothing for a clip the song does not hold", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SYNTH, false);
		ic::LegacySide legacy{rig};
		legacy.enter();
		const project::ClipAddress gone{.clip_id = 0xFFFFFFF0U};
		for (const auto& row : facts().rows_on_screen(gone, 0)) {
			expect(row.has_value()).to_equal(false);
		}
		expect(facts().screen(gone).has_value()).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(clip_rows_spec, clip_rows)
