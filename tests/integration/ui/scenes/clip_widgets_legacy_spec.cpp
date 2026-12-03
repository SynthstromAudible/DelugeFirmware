/// @file
/// @brief The accidental-row and row-blink widgets against the legacy view's own images: on the scale-mode clip with
///        an accidental, `AccidentalRows::render` over the in-scale row's `renderRow` equals `clip_row` plus
///        `accidental_row` over the same notes, and the audition pad under `blinkSelectedNoteRow` equals `row_blink`
///        on both phases.
///
/// The widgets' inputs are built from the song here, square by square, so the legacy images are the goldens.

#include "support/clip_note_rig.h"
#include "support/note_edit_rig.h"
#include "unit/ui/widgets/support/frames.h"

#include "gui/ui/note_edit_seam.h"
#include "gui/views/accidental_rows.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/iterance.h"
#include "ui/widgets/grid/accidental_rows.h"
#include "ui/widgets/grid/row_blink.h"
#include "ui/widgets/grid/rows.h"

#include "cppspec.hpp"

#include "support/printers/rgb_printer.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace widgets = deluge::ui::widgets::grid;
namespace note_edit = deluge::gui::ui::note_edit;
using deluge::ui::test::GridRig;

namespace {

constexpr RGB kRowColour{200, 40, 120};
constexpr int32_t kMainCols = 16;

/// @brief One more note on @p pitch's row: @p squares squares long from tick @p pos.
void add_note_at(InstrumentClip* clip, int32_t pitch, int32_t pos, int32_t length, int32_t velocity) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	ModelStackWithNoteRow* row = clip->getOrCreateNoteRowForYNote(pitch, stack);
	(void)row->getNoteRow()->attemptNoteAdd(pos, length, velocity, deluge::project::kProbabilityValueCount,
	                                        deluge::project::Iterance{},
	                                        std::to_underlying(deluge::project::FillMode::OFF), row, nullptr);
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

} // namespace

// clang-format off
describe clip_widgets_legacy("ui::widgets::grid::accidental_row and row_blink against the legacy clip view", $ {
	it("draws the in-scale row and its accidentals as AccidentalRows::render does", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::prepare_scale_synth();
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		const int32_t x_scroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
		const int32_t y = cn::rows_of(cn::SongKind::SCALE_SYNTH).r0;
		const int32_t accidental_pitch = clip->noteRows[0].y() + 1;
		// A note several squares long over the in-scale row's own notes, and one starting inside a square.
		add_note_at(clip, accidental_pitch, 2 * zoom, 3 * zoom, 110);
		add_note_at(clip, accidental_pitch, 10 * zoom + zoom / 2, zoom, 70);

		NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
		expect(row).not_().to_be_null();
		const AccidentalRows::Layout layout;
		const auto hidden = layout.hiddenYNotes(y);
		expect(hidden.has_value()).to_equal(true);

		// Legacy's image of the row.
		RGB legacy[kDisplayWidth + kSideBarWidth] = {};
		uint8_t occupancy[kDisplayWidth + kSideBarWidth] = {};
		row->renderRow(&instrumentClipView, kRowColour, kRowColour.forTail(), kRowColour.forBlur(), legacy, occupancy,
		               true, clip->loopLength(), true, kDisplayWidth, x_scroll, zoom, 0, kDisplayWidth, false);
		AccidentalRows::render(*hidden, kRowColour, true, &instrumentClipView, legacy, occupancy, kDisplayWidth,
		                       x_scroll, zoom);

		// The widgets', from the same notes.
		GridRig r;
		const std::vector<widgets::NoteCell> own = cells_of(*row, x_scroll, zoom, true);
		(void)widgets::clip_row(r.frame, 0, {.colour = kRowColour, .tail_colour = kRowColour.forTail(),
		                                     .blur_colour = kRowColour.forBlur(), .notes = own});
		std::bitset<16> own_cols;
		for (int32_t x = 0; x < kMainCols; x++) {
			own_cols.set(static_cast<size_t>(x), r.grid.at(x, 0) != RGB{});
		}
		std::vector<widgets::NoteCell> hidden_cells;
		for (int32_t pitch = hidden->first; pitch <= hidden->last; pitch++) {
			if (NoteRow* h = clip->getNoteRowForYNote(pitch); h != nullptr) {
				const auto cells = cells_of(*h, x_scroll, zoom, true);
				hidden_cells.insert(hidden_cells.end(), cells.begin(), cells.end());
			}
		}
		expect(hidden_cells.empty()).to_equal(false);
		widgets::accidental_row(r.frame, 0, {.colour = kRowColour, .tails = true, .notes = hidden_cells, .own = own_cols});

		bool washed = false;
		for (int32_t x = 0; x < kMainCols; x++) {
			expect(r.grid.at(x, 0)).to_equal(legacy[x]);
			washed = washed || (!own_cols.test(static_cast<size_t>(x)) && legacy[x] != RGB{});
		}
		expect(washed).to_equal(true);
	});

	it("blinks the edited row's audition square as blinkSelectedNoteRow does", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		cn::prepare_scale_synth();
		auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const int32_t y = cn::rows_of(cn::SongKind::SCALE_SYNTH).r1;
		instrumentClipView.recalculateColours();
		note_edit::take(note_edit::Surface::CLIP_GRID);
		note_edit::take(note_edit::Surface::MENU_NOTE_ROW);
		note_edit::select_row(static_cast<uint8_t>(y), deluge::project::ClipId{}, std::nullopt,
		                      static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong)));
		const RGB colour =
		    clip->getMainColourFromY(clip->getYNoteFromYDisplay(y, currentSong),
		                             clip->getNoteRowOnScreen(y, currentSong)->getColourOffset(clip));

		note_edit::start_blink();
		for (const bool on : {true, false}) {
			// start_blink leaves the flash off; toggle_flash flips it, as blinkSelectedNoteRow does.
			if (note_edit::flash_on() != on) {
				note_edit::toggle_flash();
			}
			RGB image[kDisplayWidth + kSideBarWidth] = {};
			instrumentClipView.drawAuditionSquare(static_cast<uint8_t>(y), image);
			GridRig r;
			widgets::row_blink(r.frame, kDisplayWidth + 1, 0, colour.forBlur(), on);
			expect(r.grid.at(kDisplayWidth + 1, 0)).to_equal(image[kDisplayWidth + 1]);
			expect(r.grid.at(kDisplayWidth, 0)).to_equal(RGB{});
		}
		note_edit::stop_blink();
		note_edit::give_up(note_edit::Surface::MENU_NOTE_ROW);
		note_edit::give_up(note_edit::Surface::CLIP_GRID);
	});
});
// clang-format on

DELUGE_SPEC(clip_widgets_legacy_spec, clip_widgets_legacy)
