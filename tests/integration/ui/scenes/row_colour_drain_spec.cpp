/// @file
/// @brief Row colours after an undo: the undo raises `Dirty::NoteRows` and the notify drain works the clip view's row
///        colours out again before the grid is redrawn, so an undone kit row drag draws each row in its own colour.

#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

// clang-format off
describe row_colour_drain("gui/ui the notify drain's row colours after an undo", $ {
	it("draws an undone kit row drag in the colours its rows' pitches have, with no recalculation of its own", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::KIT, false);
		ic::LegacySide legacy{rig};
		legacy.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto play = [&](const cn::Steps& steps) {
			for (const diff::Step& step : steps.s) {
				at += 1;
				legacy.feed(step, at);
				at += step.wait_ms;
			}
			return legacy.frame(at);
		};
		const cn::Rows k = cn::rows_of(cn::SongKind::KIT);
		const diff::Frame before = play(cn::Steps{}.idle(100));
		const diff::Frame dragged = play(cn::Steps{}
		                                     .down(17, k.r0)
		                                     .down(16, k.r0)
		                                     .turn(EncoderRole::Vertical, 1)
		                                     .up(16, k.r0)
		                                     .up(17, k.r0)
		                                     .idle(200));
		expect(diff::describe_pads(dragged, {})).not_().to_equal(diff::describe_pads(before, {}), "the drag moves rows");
		const diff::Frame undone = play(cn::Steps{}.back().idle(500));
		// The same rows drawn again from colours worked out afresh.
		instrumentClipView.recalculateColours();
		uiNeedsRendering(&instrumentClipView);
		const diff::Frame fresh = play(cn::Steps{}.idle(100));
		expect(diff::describe_pads(undone, {})).to_equal(diff::describe_pads(fresh, {}));
	});
});
// clang-format on

DELUGE_SPEC(row_colour_drain_spec, row_colour_drain)
