/// @file
/// @brief The note grid and the clip sidebar's rows against the legacy instrument clip view's own frames: for a synth,
///        a kit, a scale-mode synth and a CV clip, stopped and playing at two fixed ticks, the legacy view's
///        `renderMainPads` and `renderSidebar` with its tick squares substituted as the pad driver sends them
///        (`PadLEDs::prepareColour`) equal `note_grid` and `clip_sidebar` drawn from a `NoteGrid` and a `ClipSidebar`
///        built here from the same song, pad for pad.
///
/// Every field is built from the model and the note-editing session as the scene's present step reads them: the rows
/// on screen, their notes windowed into columns at the clip's scroll and zoom, the colours the clip gives each pitch,
/// the hidden pitches of the song's key, the rows' lengths, the play position. No legacy drawing function feeds the
/// views, so the legacy images are the goldens.

#include "support/clip_note_rig.h"
#include "support/note_edit_rig.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/colour/pad_colour.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "music/accidental_display.h"
#include "music/spelling.h"
#include "music/utils.h"
#include "playback/playback_handler.h"
#include "project/iterance.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/note_grid.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/rows.h"
#include "ui/widgets/grid/sidebar.h"
#include "util/note_editor_open.h"
#include "util/sound_menu_open.h"

#include "cppspec.hpp"

#include "support/printers/rgb_printer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "support/spec_main.h"

/// `PlaybackHandler`'s "the swung-tick answer is zero" latch (`playback/playback_handler.cpp`): held, a clip's live
/// position is its last processed one, so a frame shows the tick the case set.
extern bool currentlyActioningSwungTickOrResettingPlayPos;

namespace PadLEDs {
extern uint8_t slowFlashColours[kDisplayHeight];
} // namespace PadLEDs

namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace widgets = deluge::ui::widgets::grid;
namespace views = deluge::ui::views::grid;
namespace note_edit = deluge::gui::ui::note_edit;
using deluge::ui::test::GridRig;

namespace {

constexpr int32_t kMainCols = kDisplayWidth;
constexpr int32_t kCols = kDisplayWidth + kSideBarWidth;
constexpr RGB kPlayheadColour{130, 120, 130};

[[nodiscard]] int32_t floor_div(int32_t a, int32_t b) {
	return a >= 0 ? a / b : -((-a + b - 1) / b);
}

[[nodiscard]] int32_t ceil_div(int32_t a, int32_t b) {
	return -floor_div(-a, b);
}

/// @brief The note's fill, in the widget's terms.
[[nodiscard]] widgets::NoteFill fill_of(Note& note) {
	switch (static_cast<deluge::project::FillMode>(note.getFill())) {
	case deluge::project::FillMode::FILL:
		return widgets::NoteFill::Fill;
	case deluge::project::FillMode::NOT_FILL:
		return widgets::NoteFill::NotFill;
	default:
		return widgets::NoteFill::Off;
	}
}

/// @brief The scroll and zoom the clip shows at, and whether a note draws its tail.
struct Window {
	int32_t x_scroll;
	int32_t zoom;
	bool tails;
};

/// @brief One note spanning [@p pos, @p pos + @p length) as a cell, when any of it is on the main pads.
void push_cell(std::vector<widgets::NoteCell>& out, Note& note, int32_t pos, int32_t length, const Window& w) {
	const int32_t offset = pos - w.x_scroll;
	const int32_t col = floor_div(offset, w.zoom);
	const int32_t end = ceil_div(offset + length, w.zoom);
	if (col >= kMainCols || end <= 0) {
		return;
	}
	const int32_t first = std::max(col, -1);
	out.push_back({.start_col = static_cast<int16_t>(first),
	               .len_cols = static_cast<uint8_t>(std::min(end, kMainCols + 1) - first),
	               .velocity = static_cast<uint8_t>(note.getVelocity()),
	               .starts_within = offset != col * w.zoom,
	               .tail = w.tails,
	               .fill = fill_of(note),
	               .non_default_params = note.getProbability() != deluge::project::kProbabilityValueCount
	                                     || note.getIterance() != deluge::project::kIteranceOff
	                                     || note.getFill() != std::to_underlying(deluge::project::FillMode::OFF)});
}

/// @brief A row's notes as cells: each note where it starts, and the last note's tail again from a loop earlier when
///        it runs past the row's end (a tail wrapping in at the left).
[[nodiscard]] std::vector<widgets::NoteCell> cells_of(NoteRow& row, int32_t loop_length, const Window& w) {
	std::vector<widgets::NoteCell> cells;
	if (row.notes.empty()) {
		return cells;
	}
	Note& last = row.notes[row.notes.size() - 1];
	if (w.tails && last.pos + last.getLength() > loop_length) {
		std::vector<widgets::NoteCell> wrapped;
		push_cell(wrapped, last, last.pos - loop_length, last.getLength(), w);
		for (widgets::NoteCell& c : wrapped) {
			if (c.start_col >= 0) {
				continue; // a wrapped note's start is never drawn
			}
			cells.push_back(c);
		}
	}
	for (Note& note : row.notes) {
		push_cell(cells, note, note.pos, note.getLength(), w);
	}
	return cells;
}

/// @brief A row's effective length: its own when it has one, else the clip's.
[[nodiscard]] int32_t length_of(const InstrumentClip& clip, const NoteRow* row) {
	return row != nullptr && row->loopLengthIfIndependent() != 0 ? row->loopLengthIfIndependent() : clip.loopLength();
}

/// @brief What the views draw, built from the current song; the spans point into the vectors here, so it stays put.
struct Built {
	std::array<std::vector<widgets::NoteCell>, kDisplayHeight> own;
	std::array<std::vector<std::vector<widgets::NoteCell>>, kDisplayHeight> hidden_cells;
	std::array<std::vector<std::span<const widgets::NoteCell>>, kDisplayHeight> hidden;
	views::NoteGrid grid;
	views::ClipSidebar sidebar{.macros = false, .cells = {}};

	Built() { build(); }
	Built(const Built&) = delete;
	Built& operator=(const Built&) = delete;

private:
	void build() {
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const bool kit = clip->output->type == OutputType::KIT;
		const auto& persistent = currentSong->persistentView;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory);
		const deluge::music::MusicalKey& key = currentSong->project.scale.key;
		const std::optional<deluge::music::SpelledKey> spelled =
		    clip->isScaleModeClip() && !kit ? std::optional<deluge::music::SpelledKey>{key} : std::nullopt;

		const bool clock = playbackHandler.isEitherClockActive() && currentSong->isClipActive(clip)
		                   && playbackHandler.ticksLeftInCountIn == 0;
		const auto square_of = [&](int32_t pos) -> uint8_t {
			const int32_t square = floor_div(pos - persistent.xScroll[NAVIGATION_CLIP],
			                                 static_cast<int32_t>(persistent.xZoom[NAVIGATION_CLIP]));
			return square >= 0 && square < kMainCols ? static_cast<uint8_t>(square) : widgets::kNoTickSquare;
		};
		const uint8_t clip_square =
		    clock ? square_of(static_cast<int32_t>(clip->getLivePos())) : widgets::kNoTickSquare;
		grid.show_ticks = PadLEDs::flashCursor == FLASH_CURSOR_SLOW && currentUIMode != UI_MODE_HORIZONTAL_SCROLL;
		grid.muted_tick = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED);

		sidebar.status.active = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_ACTIVE);
		sidebar.status.stopped = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED);
		std::array<views::ClipSidebarRow, kDisplayHeight> side{};
		const bool in_note_editor =
		    deluge::gui::views::clip_automation_notes_root() || deluge::gui::ui::noteRowEditorOpen();
		const bool selecting_ranges = deluge::gui::ui::rangeDependentMenuOpen();

		for (int32_t y = 0; y < kDisplayHeight; y++) {
			ModelStackWithNoteRow* row_stack = clip->getNoteRowOnScreen(y, stack);
			NoteRow* row = row_stack->getNoteRowAllowNull();
			const int32_t pitch = clip->getYNoteFromYDisplay(y, currentSong);
			const RGB colour = clip->getMainColourFromY(pitch, row != nullptr ? row->getColourOffset(clip) : 0);
			const Window w{.x_scroll = persistent.xScroll[NAVIGATION_CLIP],
			               .zoom = static_cast<int32_t>(persistent.xZoom[NAVIGATION_CLIP]),
			               .tails = clip->allowNoteTails(row_stack)};
			const int32_t length = length_of(*clip, row);

			views::NoteGridRow& out = grid.rows[y];
			if (row != nullptr) {
				own[y] = cells_of(*row, length, w);
			}
			out.row = {.colour = colour,
			           .tail_colour = colour.forTail(),
			           .blur_colour = colour.forBlur(),
			           .notes = own[y],
			           .fill_mode_active = currentSong->isFillModeActive(),
			           .note_editor = deluge::gui::ui::noteEditorOpen()};
			if (spelled) {
				if (const auto pitches = deluge::music::hidden_pitches(*spelled, pitch)) {
					for (int32_t p = pitches->first; p <= pitches->last; p++) {
						NoteRow* hidden_row = clip->getNoteRowForYNote(p);
						if (hidden_row != nullptr && !hidden_row->notes.empty()) {
							hidden_cells[y].push_back(cells_of(*hidden_row, length_of(*clip, hidden_row), w));
						}
					}
					hidden[y].assign(hidden_cells[y].begin(), hidden_cells[y].end());
					out.hidden = hidden[y];
					out.hidden_tails = w.tails;
				}
			}
			const int32_t grey_from = std::max(floor_div(length - 1 - w.x_scroll, w.zoom) + 1, 0);
			for (int32_t x = grey_from; x < kMainCols; x++) {
				out.undefined.set(static_cast<size_t>(x));
			}

			uint8_t square = clip_square;
			if (clock && row != nullptr && row->hasIndependentPlayPos()) {
				square = square_of(static_cast<int32_t>(row->getLivePos(row_stack)));
			}
			const widgets::TickColour tick_colour = row != nullptr && row->muted() ? widgets::TickColour::Muted
			                                        : clip->getCurrentlyRecordingLinearly()
			                                            ? widgets::TickColour::Red
			                                            : widgets::TickColour::Normal;
			grid.ticks[y] = {.col = square, .colour = tick_colour};

			Drum* const drum = row != nullptr ? row->drum : nullptr;
			views::ClipSidebarRow& s = side[y];
			if (!(kit && row == nullptr)) {
				widgets::StatusPad mute;
				mute.active = row == nullptr || !row->muted();
				mute.midi_flash_on = view.midiLearnFlashOn;
				mute.has_midi_command = drum != nullptr && drum->muteMIDICommand.containsSomething();
				mute.midi_learn_selected = view.thingPressedForMidiLearn == MidiLearn::NOTEROW_MUTE && drum != nullptr
				                           && &drum->muteMIDICommand == view.learnedThing;
				s.mute = mute;
			}
			widgets::AuditionPad& a = s.audition;
			a.row_colour = colour;
			a.pressed = note_edit::row_auditioned(static_cast<uint8_t>(y));
			a.midi_flash_on = view.midiLearnFlashOn;
			a.midi_assigned = kit ? drum != nullptr && drum->midiInput.containsSomething()
			                      : static_cast<Instrument*>(clip->output)->midiInput.containsSomething();
			a.holding_for_learn = view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT
			                      || (view.thingPressedForMidiLearn == MidiLearn::DRUM_INPUT && drum != nullptr
			                          && &drum->midiInput == view.learnedThing);
			a.in_note_editor = in_note_editor;
			a.kit = kit;
			a.selected_drum = kit && drum != nullptr && drum == static_cast<Kit*>(clip->output)->selected_drum();
			a.affect_entire_hidden =
			    kit && getCurrentUI()->getUIContextType() != UIType::INSTRUMENT_CLIP && clip->affectEntire;
			a.scale_mode_button = currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED;
			a.root_note = !kit && deluge::music::isSameNote(pitch, key.rootNote);
			a.selecting_ranges = selecting_ranges;
			a.within_range = selecting_ranges && deluge::gui::ui::noteWithinCurrentRange(pitch);
			s.blink = in_note_editor && y == InstrumentClipView::selected_row_y();
			s.flash_on = note_edit::flash_on();
		}
		sidebar.rows = side;
	}
};

/// @brief What one comparison found: each pad the views painted differently from legacy's frame, and how much of the
///        legacy frame was lit, so a comparison of two dark grids does not pass.
struct Comparison {
	std::string mismatches;
	int32_t lit_main = 0;
	int32_t lit_side = 0;
	int32_t playhead = 0;
	int32_t hidden_rows = 0;
	int32_t undefined = 0;
	int32_t wrapped = 0;
};

/// @brief Legacy's frame of the current clip against the views' drawn from the song.
[[nodiscard]] Comparison compare(std::string_view label) {
	instrumentClipView.recalculateColours();
	static RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth];
	uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	std::ranges::fill(std::span{&image[0][0], static_cast<size_t>(kDisplayHeight * kCols)}, RGB{});
	(void)instrumentClipView.renderMainPads(0xFFFFFFFFu, image, occupancy, true);
	(void)instrumentClipView.renderSidebar(0xFFFFFFFFu, image, occupancy);
	instrumentClipView.graphicsRoutine();

	const Built built;
	GridRig r;
	views::note_grid(r.frame, built.grid);
	views::clip_sidebar(r.frame, kDisplayWidth, built.sidebar);

	Comparison out;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kCols; x++) {
			const RGB legacy = PadLEDs::prepareColour(x, y, image[y][x]);
			const RGB ours = r.grid.at(x, y);
			if (legacy != ours) {
				out.mismatches += std::format("{} pad ({},{}): legacy {},{},{} views {},{},{}\n", label, x, y, legacy.r,
				                              legacy.g, legacy.b, ours.r, ours.g, ours.b);
			}
			if (legacy != RGB{}) {
				(x < kMainCols ? out.lit_main : out.lit_side)++;
			}
			out.playhead += legacy == kPlayheadColour ? 1 : 0;
		}
		out.hidden_rows += static_cast<int32_t>(built.hidden[y].size());
		out.undefined += static_cast<int32_t>(built.grid.rows[y].undefined.count());
		out.wrapped += static_cast<int32_t>(
		    std::ranges::count_if(built.own[y], [](const widgets::NoteCell& c) { return c.start_col < 0; }));
	}
	return out;
}

/// @brief The case's own state: the clip view the root, the flash cursor Slow and no tick square latched, the swung-
///        tick latch held so the play position is the one set; all put back on scope exit.
struct Frames {
	uint8_t saved_cursor = PadLEDs::flashCursor;
	bool saved_latch = currentlyActioningSwungTickOrResettingPlayPos;

	Frames() {
		PadLEDs::flashCursor = FLASH_CURSOR_SLOW;
		std::ranges::fill(PadLEDs::slowFlashSquares, 255);
		std::ranges::fill(PadLEDs::slowFlashColours, 0);
		PadLEDs::greyoutCols = 0;
		PadLEDs::greyoutRows = 0;
		currentUIMode = UI_MODE_NONE;
		currentlyActioningSwungTickOrResettingPlayPos = true;
		changeRootUI(&instrumentClipView);
	}
	Frames(const Frames&) = delete;
	Frames& operator=(const Frames&) = delete;
	~Frames() {
		note_edit::end_auditions();
		std::ranges::fill(PadLEDs::slowFlashSquares, 255);
		PadLEDs::flashCursor = saved_cursor;
		currentlyActioningSwungTickOrResettingPlayPos = saved_latch;
		currentUIMode = UI_MODE_NONE;
	}
};

/// @brief A fresh song of @p kind with its second row muted and its first row's audition held, compared stopped and
///        then playing with the clip at ticks 48 and 64; @p prepare runs on the fresh song first.
/// @return The stopped comparison, for what a case adds to the song.
template <class Self>
Comparison expect_frames_match(Self& self, cn::SongKind kind, void (*prepare)() = nullptr) {
	ne::Rig rig{cn::base_kind(kind)};
	if (const cn::Preparation p = cn::kind_preparation(kind); p != nullptr) {
		p();
	}
	if (prepare != nullptr) {
		prepare();
	}
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	expect(currentSong->persistentView.tripletsOn).to_be_false();
	const cn::Rows rows = cn::rows_of(kind);
	if (NoteRow* muted = clip->getNoteRowOnScreen(rows.r1, currentSong); muted != nullptr) {
		muted->setMuted(true);
	}
	Frames frames;
	note_edit::audition_press(rows.r0, deluge::project::ClipId{}, std::nullopt,
	                          static_cast<int16_t>(clip->getYNoteFromYDisplay(rows.r0, currentSong)));

	const Comparison stopped = compare("stopped");
	expect(stopped.mismatches).to_equal(std::string{});
	expect(stopped.lit_main).to_be_greater_than(3);
	expect(stopped.lit_side).to_be_greater_than(3);
	expect(stopped.playhead).to_equal(0);
	if (kind == cn::SongKind::SCALE_SYNTH) {
		expect(stopped.hidden_rows).to_be_greater_than(0);
	}

	ne::Rig::play();
	for (const int32_t tick : {48, 64}) {
		clip->lastProcessedPos = tick;
		const Comparison playing = compare(std::format("tick {}", tick));
		expect(playing.mismatches).to_equal(std::string{});
		expect(playing.playhead).to_be_greater_than(0);
	}
	return stopped;
}

/// @brief One more note on the scale-mode clip's accidental, a square long on the first row's own note at square 2: the
///        row's own note keeps that square.
void accidental_under_own_note() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	ModelStackWithNoteRow* row = clip->getNoteRowForYNote(clip->noteRows[0].y() + 1, stack);
	ne::detail::add_note(row, ne::kNoteSquares[0][0], 70);
}

/// @brief The clip zoomed out to twice its zoom: the first row's side-by-side notes share a square, and the clip ends
///        halfway across, the rest the undefined area.
void zoom_out() {
	auto& zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	zoom *= 2;
}

/// @brief A note on the clip's first row running two squares past its end, wrapping in at the left, and the third
///        row given its own length of ten squares.
void wrap_and_short_row() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	const int32_t zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	ModelStackWithNoteRow* first = clip->getNoteRowOnScreen(ne::kNoteRows[0], stack);
	const int32_t end = clip->loopLength();
	(void)first->getNoteRow()->attemptNoteAdd(end - zoom, 3 * zoom, 100, deluge::project::kProbabilityValueCount,
	                                          deluge::project::Iterance{},
	                                          std::to_underlying(deluge::project::FillMode::OFF), first);
	NoteRow* third = clip->getNoteRowOnScreen(ne::kNoteRows[2], currentSong);
	third->setLoopLengthIfIndependent(10 * zoom);
}

} // namespace

// clang-format off
describe note_grid_legacy("ui::views::grid::note_grid and clip_sidebar against the legacy clip view", $ {
	it("draws a synth clip's frames as the legacy view does, stopped and playing", _ {
		expect_frames_match(self, cn::SongKind::SYNTH);
	});

	it("draws a kit clip's frames as the legacy view does, stopped and playing", _ {
		expect_frames_match(self, cn::SongKind::KIT);
	});

	it("draws a scale-mode synth clip's frames, accidentals and the root row, as the legacy view does", _ {
		expect_frames_match(self, cn::SongKind::SCALE_SYNTH, accidental_under_own_note);
	});

	it("draws a CV clip's frames as the legacy view does, stopped and playing", _ {
		expect_frames_match(self, cn::SongKind::CV);
	});

	it("draws a tail wrapping in from the loop's end and a row's own shorter length as the legacy view does", _ {
		const Comparison c = expect_frames_match(self, cn::SongKind::SYNTH, wrap_and_short_row);
		expect(c.wrapped).to_be_greater_than(0);
		expect(c.undefined).to_equal(6);
	});

	it("draws a zoomed-out synth and kit, with the undefined area past the clip's end, as the legacy view does", _ {
		expect(expect_frames_match(self, cn::SongKind::SYNTH, zoom_out).undefined).to_be_greater_than(0);
		expect(expect_frames_match(self, cn::SongKind::KIT, zoom_out).undefined).to_be_greater_than(0);
	});
});
// clang-format on

DELUGE_SPEC(note_grid_legacy_spec, note_grid_legacy)
