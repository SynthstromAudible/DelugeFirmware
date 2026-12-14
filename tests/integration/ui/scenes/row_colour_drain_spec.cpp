/// @file
/// @brief Row colours as the model's fact: a scale change, its undo and a row's colour shift raise `Dirty::RowColours`,
///        and its drain fires the device hook that follows a colour change once, however many raised it; a refill of
///        legacy's colour cache raises nothing and fires the hook once. And after an undo the drain works the clip
///        view's row colours out again before the grid is redrawn, so an undone kit row drag draws each row in its own
///        colour.

#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "base/notify/dirty_set.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/row_colours.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/instrument_clip_view.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_scale.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"

#include "cppspec.hpp"

#include <cstdint>
#include <optional>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
namespace notify = deluge::base::notify;
using deluge::gui::ui::row_colour_hook_count;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief The synth song on the legacy clip view, nothing pending.
struct OnClipView {
	ne::Rig rig{ne::SongKind::SYNTH};
	ic::LegacySide legacy{rig};
	OnClipView() {
		ic::configure(rig, ic::SongKind::SYNTH, false);
		legacy.enter();
		(void)notify::dirty().drain();
	}
};

/// @brief Drain what is pending and apply it as the main loop does.
/// @return Whether the drain held `Dirty::RowColours`.
bool drain_row_colours() {
	const notify::DirtySet d = notify::dirty().drain();
	apply_drained_facts(d);
	return d.has(notify::Dirty::RowColours);
}

/// @brief The address of the note row the rig's notes are on.
deluge::project::RowAddress note_row() {
	auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	NoteRow* row = clip.getNoteRowOnScreen(ne::kNoteRows[0], currentSong);
	return *deluge::bridge::address_of(clip, *row);
}

} // namespace

// clang-format off
describe row_colour_drain("gui/ui row colours, the model's fact and the hook that follows it", $ {
	it("raises the fact for a root change and for its undo, the drain firing the hook once each", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::ChangeRoot{.root = 2})).to_equal(Error::NONE);
		expect(row_colour_hook_count()).to_equal(before);
		expect(drain_row_colours()).to_be_true("the root change raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 1);
		actionLogger.undo();
		expect(drain_row_colours()).to_be_true("the undo raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 2);
	});

	it("raises the fact for a row's colour shift, firing the hook only at the drain", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		expect(deluge::gui::shell_host::shift_row_colour(note_row(), 1).has_value()).to_be_true("the row shifts");
		expect(row_colour_hook_count()).to_equal(before);
		expect(drain_row_colours()).to_be_true("the shift raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 1);
	});

	it("fires the hook once for a drain however many changes raised the fact", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::ChangeRoot{.root = 5})).to_equal(Error::NONE);
		(void)deluge::gui::shell_host::shift_row_colour(note_row(), 3);
		expect(drain_row_colours()).to_be_true("the changes raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 1);
	});

	it("raises nothing for a refill of legacy's colour cache, which fires the hook once", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		deluge::gui::ui::refresh_legacy_row_colours();
		expect(row_colour_hook_count()).to_equal(before + 1);
		expect(notify::dirty().drain().has(notify::Dirty::RowColours)).to_be_false("no fact raised");
	});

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
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		uiNeedsRendering(&instrumentClipRootView());
		const diff::Frame fresh = play(cn::Steps{}.idle(100));
		expect(diff::describe_pads(undone, {})).to_equal(diff::describe_pads(fresh, {}));
	});
});
// clang-format on

DELUGE_SPEC(row_colour_drain_spec, row_colour_drain)
