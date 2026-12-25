/// @file
/// @brief What the arranger takes from the model's facts in place of calls into it: a take's new output ends the hold
///        the view was in, and the rows follow the arrangement's row scroll an undo puts back.

#include "base/notify/dirty_set.h"
#include "model/song/song.h"
#include "ports/host_ports.h"
#include "project/topology/ids.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "support/note_edit_fakes.h"
#include "support/song_fixture.h"

#include "fakes.h"

#include "ui/scenes/arranger/arranger_scene.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

#include "ui/scenes/bind/ports/ports.h"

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

/// @brief The host's ports with a recording track audition and a UI that says whether the arranger is the one on
///        screen, given to the arranger scene for the scope; the host's put back after.
struct FakedPorts {
	deluge::ui::scenes::bind::Ports ports = deluge::ports::host_ports();
	spec::RecordingTrackAudition audition;
	deluge::ui::scenes::bind::test::FakeUiFacts ui;
	explicit FakedPorts(bool arranger_on_screen) {
		ui.root_is_current = arranger_on_screen;
		ports.track_audition = &audition;
		ports.ui = &ui;
		scene().set_ports(&ports);
	}
	~FakedPorts() { scene().set_ports(&deluge::ports::host_ports()); }
	FakedPorts(const FakedPorts&) = delete;
	FakedPorts& operator=(const FakedPorts&) = delete;
	/// @return How many times the knobs' stutter was asked to end.
	[[nodiscard]] std::ptrdiff_t stutter_ends() const {
		return std::ranges::count(audition.calls, std::string{"end_knobs_stutter"});
	}
};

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
		expect(scene().held_track().has_value()).to_equal(true, "held");
		(void)spec::add_session_synth(rig.f, "TAKE");
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(scene().held_track().has_value()).to_equal(false, "the hold ended");
		hand.up(kAudition, 1);
	});

	it("ends the stutter the knobs hold, with the hold, when a take makes a new output", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 1);
		FakedPorts faked{true};
		(void)spec::add_session_synth(rig.f, "TAKE");
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(faked.stutter_ends()).to_equal(std::ptrdiff_t{1});
		hand.up(kAudition, 1);
	});

	it("points the knobs at the held track again when its row may play another clip", _ {
		for (const Dirty fact : {Dirty::ActiveClipChanged, Dirty::OutputChanged}) {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.enter();
			Hand hand{side};
			hand.down(kAudition, 1);
			FakedPorts faked{true};
			const auto pointed = [&] {
				return std::ranges::count_if(faked.audition.calls,
				                             [](const std::string& c) { return c.starts_with("point_knobs"); });
			};
			const std::ptrdiff_t before = pointed();
			scene().on_model_changed(only(fact));
			expect(pointed()).to_equal(before + 1);
			scene().on_model_changed(only(Dirty::Oled));
			expect(pointed()).to_equal(before + 1, "a redraw alone points nothing");
			hand.up(kAudition, 1);
		}
	});

	it("leaves the stutter alone when the change makes no new track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		FakedPorts faked{true};
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(faked.stutter_ends()).to_equal(std::ptrdiff_t{0});
	});

	it("leaves the hold and the stutter to the UI over the view", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 1);
		FakedPorts faked{false};
		(void)spec::add_session_synth(rig.f, "TAKE");
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(faked.stutter_ends()).to_equal(std::ptrdiff_t{0});
		expect(scene().held_track().has_value()).to_equal(true, "still held");
		hand.up(kAudition, 1);
	});

	it("keeps the hold through a change to the output that makes no new track", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(kAudition, 1);
		scene().on_model_changed(only(Dirty::OutputChanged));
		expect(scene().held_track().has_value()).to_equal(true, "still held");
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
