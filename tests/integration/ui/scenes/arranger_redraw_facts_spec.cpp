/// @file
/// @brief What the arranger takes from the model's facts in place of calls into it: a take's new output ends the hold
///        the view was in, and the rows follow the arrangement's row scroll an undo puts back.

#include "base/notify/dirty_set.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "support/song_fixture.h"

#include "ui/scenes/arranger/arranger_scene.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
namespace spec = deluge::ui::scenes::spec;
using ab::Hand;
using ab::kAudition;
using deluge::base::notify::Dirty;
using deluge::base::notify::DirtySet;

namespace {

deluge::ui::scenes::arranger::ArrangerScene& scene() {
	return deluge::ui::scenes::arranger::arranger_scene();
}

/// @return A set holding @p fact alone.
DirtySet only(Dirty fact) {
	DirtySet set;
	set.raise(fact);
	return set;
}

} // namespace

// clang-format off
describe arranger_redraw_facts("scenes/arranger: facts in place of calls", $ {
	it("ends the hold it was in when a take makes a new output", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 1);
		expect(scene().held_track().has_value()).to_be_true("held");
		(void)spec::add_session_synth(rig.f, "TAKE");
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(scene().held_track().has_value()).to_be_false("the hold ended");
		hand.up(kAudition, 1);
	});

	it("keeps the hold through a change to the output that makes no new track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 1);
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(scene().held_track().has_value()).to_be_true("still held");
		hand.up(kAudition, 1);
	});

	it("reads its rows again from the row scroll an undo puts back", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		currentSong->persistentView.arrangementYScroll = -2;
		scene().on_model_changed(only(Dirty::GridMain));
		expect(scene().rows()[0]).to_equal(std::optional<deluge::project::TrackId>{}, "scrolled away from the first track");
		currentSong->persistentView.arrangementYScroll = 0;
		scene().on_model_changed(only(Dirty::GridMain));
		expect(scene().rows()[0]).to_equal(std::optional{ar::track(0)}, "the first track is back on the first row");
	});
});
// clang-format on

DELUGE_SPEC(arranger_redraw_facts_spec, arranger_redraw_facts)
