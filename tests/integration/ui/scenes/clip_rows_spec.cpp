/// @file
/// @brief `bind::ClipRowFacts` against the legacy instrument clip view: the main pads painted from the port's rows and
///        cells (`clip_row`, then `accidental_row` on a scale-mode row) equal `renderMainPads`'s image at every song,
///        zoom and scroll tried; the squares equal `getSquareInfo`'s; the rows, screen and drum names read as the clip.

#include "support/clip_note_rig.h"
#include "support/instrument_clip_ledger.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/ui/shell_host/clip_frames.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/views/grid/row_composite.h"
#include "ui/widgets/grid/accidental_rows.h"
#include "ui/widgets/grid/rows.h"

#include "cppspec.hpp"

#include <algorithm>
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
namespace icl = deluge::ui::test::instrument_clip_ledger;
namespace diff = deluge::ui::test::differential;
using icl::add_varied_notes;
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

/// @brief @p pads and @p occupancy as the frozen row drawing writes a row: the sixteen main columns, then two empty
///        sidebar columns.
std::string composite_text(std::string_view label, const deluge::ui::views::grid::RowComposite& c) {
	std::string colours;
	std::string occupied;
	for (int32_t x = 0; x < kMainCols + 2; ++x) {
		const RGB pad = x < kMainCols ? c.pads()[x] : RGB{};
		const uint8_t occupancy = x < kMainCols ? c.occupancy()[x] : uint8_t{0};
		colours += std::format("{}{:02x}{:02x}{:02x}", x == 0 ? "" : " ", pad.r, pad.g, pad.b);
		occupied += std::format("{}{:02x}", x == 0 ? "" : " ", occupancy);
	}
	return std::format("{}: {}\n{} occupancy: {}\n", label, colours, label, occupied);
}

/// @brief The frozen row drawing's text (`render_rows_*`), from the port: a row with notes at ticks 0, 24 and 30,
///        twelve long, its cells at @p zoom (triplets at @p triplets_level when not 0) composited, then the clip's
///        undefined columns greyed into a clear row.
std::string composite_render_text(uint32_t zoom, uint32_t triplets_level) {
	ne::Rig rig{ne::SongKind::SYNTH};
	auto& clip = current_clip();
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	ModelStackWithNoteRow* with_row = clip.getNoteRowOnScreen(ne::kNoteRows[0], stack);
	NoteRow& row = *with_row->getNoteRow();
	row.notes.clear();
	for (const int32_t pos : {0, 24, 30}) {
		(void)row.attemptNoteAdd(pos, 12, 100, project::kProbabilityValueCount, project::Iterance{},
		                         std::to_underlying(project::FillMode::OFF), with_row);
	}
	constexpr RGB kColour{200, 40, 120};
	const uint32_t length = static_cast<uint32_t>(clip.loopLength());
	deluge::ui::scenes::timeline::TimelineState at{};
	at.x_zoom = zoom;
	at.triplets_on = triplets_level != 0;
	at.triplets_level = triplets_level;
	const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(clip, row);
	std::vector<widgets::NoteCell> cells = note_cells(*address, at.square_edges(), true);
	deluge::ui::views::grid::RowComposite drawn;
	drawn.add({.colour = kColour, .tail_colour = kColour.forTail(), .blur_colour = kColour.forBlur(), .notes = cells});
	deluge::ui::views::grid::RowComposite grey;
	grey.grey(at.undefined_columns(length));
	return std::format("length={} zoom={} triplets={}\n", length, zoom, triplets_level) + composite_text("row", drawn)
	       + composite_text("undefined area", grey);
}

/// @brief The transition stores, cleared.
void clear_transition_stores() {
	for (int32_t y = 0; y < kDisplayHeight + 2; ++y) {
		std::ranges::fill(PadLEDs::imageStore[y], RGB{});
		std::ranges::fill(PadLEDs::occupancyMaskStore[y], uint8_t{0});
	}
}

/// @brief The transition stores' occupancy as the frozen occupancy file holds it.
std::string store_occupancy_text() {
	std::string out;
	for (int32_t y = 0; y < kDisplayHeight + 2; ++y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			out += std::format("{}{:02x}", x == 0 ? "" : " ", PadLEDs::occupancyMaskStore[y][x]);
		}
		out += '\n';
	}
	return out;
}

/// @brief @p text, a transition image or its occupancy, with the sidebar of the eight screen rows blanked (@p blank).
std::string without_screen_sidebar(const std::string& text, std::string_view blank) {
	std::string out;
	size_t start = 0;
	for (int32_t y = 0; start < text.size(); ++y) {
		const size_t end = text.find('\n', start);
		std::string line = text.substr(start, end - start);
		if (y >= 1 && y <= kDisplayHeight) {
			// The row's last two fields are its sidebar
			const size_t cut = line.rfind(' ', line.rfind(' ') - 1);
			line = line.substr(0, cut) + std::format(" {} {}", blank, blank);
		}
		out += line + "\n";
		start = end + 1;
	}
	return out;
}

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

	it("draws the transition image as legacy's frozen one: its pads, sidebar and off-screen rows", _ {
		for (const icl::TransitionCase& tc : icl::kTransitionCases) {
			const std::optional<std::vector<diff::Frame>> want = icl::frozen(icl::transition_file_name(tc.name));
			expect(want.has_value()).to_be_true(std::string{tc.name} + " is frozen");
			if (!want) {
				continue;
			}
			expect(want->size()).to_equal(size_t{1}, std::string{tc.name} + " is one frame");
			icl::with_transition_case(tc, [&](InstrumentClip& clip) {
				expect(icl::scene_transition_text(clip)).to_equal(want->front().model, tc.name);
			});
		}
	});

	it("composites a row's cells and greys the clip's undefined columns as legacy's frozen row drawing", _ {
		for (const auto& [zoom, level] : {std::pair{24U, 0U}, std::pair{8U, 16U}}) {
			const std::string file =
			    level == 0 ? std::format("render_rows_zoom_{}", zoom) : std::format("render_rows_zoom_{}_triplets_{}", zoom, level);
			const std::optional<std::vector<diff::Frame>> want = icl::frozen(file + ".txt");
			expect(want.has_value()).to_be_true(file + " is frozen");
			if (want) {
				expect(composite_render_text(zoom, level)).to_equal(want->front().model, file);
			}
		}
	});

	it("draws the transition stores for an open as legacy's frozen image, each lit pad occupied", _ {
		for (const icl::TransitionCase& tc : icl::kTransitionCases) {
			const std::optional<std::vector<diff::Frame>> image = icl::frozen(icl::transition_file_name(tc.name));
			const std::optional<std::vector<diff::Frame>> occupancy =
			    icl::frozen(std::format("transition_occupancy_{}.txt", tc.name));
			expect(image.has_value()).to_be_true(std::string{tc.name} + "'s image is frozen");
			expect(occupancy.has_value()).to_be_true(std::string{tc.name} + "'s occupancy is frozen");
			if (!image || !occupancy) {
				continue;
			}
			icl::with_transition_case(tc, [&](InstrumentClip& clip) {
				const project::ClipAddress at = address_of(clip);
				clear_transition_stores();
				(void)deluge::gui::shell_host::clip_transition_frame(at, deluge::gui::shell_host::FrameUse::EXPAND);
				expect(ne::store_digest()).to_equal(image->front().model, std::string{tc.name} + ": the expand");
				expect(store_occupancy_text()).to_equal(occupancy->front().model, std::string{tc.name} + ": its occupancy");
				// An explode leaves the screen rows' sidebar as it was
				clear_transition_stores();
				(void)deluge::gui::shell_host::clip_transition_frame(at, deluge::gui::shell_host::FrameUse::EXPLODE);
				expect(ne::store_digest()).to_equal(without_screen_sidebar(image->front().model, "000000"),
				                                    std::string{tc.name} + ": the explode");
				expect(store_occupancy_text()).to_equal(without_screen_sidebar(occupancy->front().model, "00"),
				                                        std::string{tc.name} + ": its occupancy");
			});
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
