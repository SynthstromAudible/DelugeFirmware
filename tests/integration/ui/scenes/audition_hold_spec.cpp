/// @file
/// @brief The model's audition holds (`live_note::audition_hold`), which a choking drum asks before it chokes: one
///        slot a display row, set by the clip grid's audition pads, released as they are let go, cleared by a freed
///        drum.

#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "model/clip/instrument_clip.h"
#include "model/instrument/audition_holds.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
namespace live_note = deluge::model::live_note;

namespace {

constexpr uint8_t kAudition = 17;

/// @brief The drum the current kit clip shows on display row @p y.
[[nodiscard]] Drum* drum_on(uint8_t y) {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? row->drum : nullptr;
}

/// @brief Feeds @p steps to @p side, a millisecond apart plus each step's wait.
void feed(diff::Side& side, const cn::Steps& steps, uint32_t& at) {
	for (const diff::Step& step : steps.s) {
		at += 1;
		side.feed(step, at);
		at += step.wait_ms;
	}
}

} // namespace

// clang-format off
describe audition_hold("model/instrument live_note's audition holds", $ {
	after_each([] { live_note::audition_release_all(); });

	it("holds a drum while any row's audition holds it", _ {
		SoundDrum a;
		SoundDrum b;
		live_note::audition_hold(2, a);
		live_note::audition_hold(5, a);
		expect(live_note::auditioned(a)).to_equal(true);
		expect(live_note::auditioned(b)).to_equal(false);
		live_note::audition_release(2);
		expect(live_note::auditioned(a)).to_equal(true, "row 5 still holds it");
		live_note::audition_release(5);
		expect(live_note::auditioned(a)).to_equal(false);
	});

	it("lets every hold go at once", _ {
		SoundDrum a;
		live_note::audition_hold(0, a);
		live_note::audition_hold(7, a);
		live_note::audition_release_all();
		expect(live_note::auditioned(a)).to_equal(false);
	});

	it("leaves no slot naming a drum once the drum is freed, so a drum made in its place is not held", _ {
		alignas(SoundDrum) std::byte storage[sizeof(SoundDrum)];
		auto* freed = new (storage) SoundDrum();
		live_note::audition_hold(3, *freed);
		freed->~SoundDrum();
		auto* in_its_place = new (storage) SoundDrum();
		expect(live_note::auditioned(*in_its_place)).to_equal(false);
		in_its_place->~SoundDrum();
	});

	it("is held by the clip grid's audition pad on a kit row and let go with it", _ {
		ne::Rig rig{ne::SongKind::KIT};
		ic::configure(rig, ic::SongKind::KIT, false);
		cn::LiveSide live{rig};
		live.enter();
		uint32_t at = diff::kFirstFrameMs;
		const cn::Rows rows = cn::rows_of(cn::SongKind::KIT);
		Drum* const drum = drum_on(rows.r1);
		expect(drum).not_().to_equal(static_cast<Drum*>(nullptr), "a drum on the row");
		expect(live_note::auditioned(*drum)).to_equal(false, "before the press");
		feed(live, cn::Steps{}.down(kAudition, rows.r1).wait(100), at);
		expect(live_note::auditioned(*drum)).to_equal(true, "while held");
		feed(live, cn::Steps{}.up(kAudition, rows.r1), at);
		expect(live_note::auditioned(*drum)).to_equal(false, "after the release");
	});

	it("moves with a scroll to the drum now under the held audition pad", _ {
		ne::Rig rig{ne::SongKind::KIT};
		ic::configure(rig, ic::SongKind::KIT, false);
		cn::LiveSide live{rig};
		live.enter();
		uint32_t at = diff::kFirstFrameMs;
		const cn::Rows rows = cn::rows_of(cn::SongKind::KIT);
		Drum* const before = drum_on(rows.r1);
		feed(live, cn::Steps{}.down(kAudition, rows.r1).wait(100), at);
		expect(live_note::auditioned(*before)).to_equal(true, "while held");
		feed(live, cn::Steps{}.turn(deluge::ui::widgets::core::EncoderRole::Vertical, 1).wait(100), at);
		Drum* const after = drum_on(rows.r1);
		expect(after).not_().to_equal(before, "the scroll moved another drum under the pad");
		expect(after).not_().to_equal(static_cast<Drum*>(nullptr), "a drum under the pad");
		expect(live_note::auditioned(*after)).to_equal(true, "the drum now under the pad");
		expect(live_note::auditioned(*before)).to_equal(false, "the drum scrolled away");
		feed(live, cn::Steps{}.up(kAudition, rows.r1), at);
	});
});
// clang-format on

DELUGE_SPEC(audition_hold_spec, audition_hold)
