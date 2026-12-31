/// @file
/// @brief `Dirty::CurrentClip`: the clip views follow the song's current clip from the fact, each from its own
///        `on_model_changed`, and nothing else moves them.

#include "base/notify/dirty_set.h"
#include "model/song/song.h"
#include "ports/host_ports.h"
#include "project/clip_address.h"
#include "support/song_fixture.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"

#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
using deluge::base::notify::Dirty;
using deluge::base::notify::DirtySet;

namespace {

/// @return A set holding @p fact alone.
DirtySet only(Dirty fact) {
	DirtySet set;
	set.raise(fact);
	return set;
}

/// @brief @p scene opened on no clip over a song whose current clip is its one clip: a redraw leaves it there, and
///        the current clip's fact opens it on the clip.
/// @return Whether it followed, and only on the fact.
template <class Scene>
bool follows(Scene& scene) {
	spec::SongFixture f = spec::make_synth_song();
	f.song->setCurrentClip(f.clip);
	scene.set_ports(&deluge::ports::host_ports());
	scene.open(std::nullopt, &f.song->project);
	scene.on_model_changed(only(Dirty::Oled));
	const bool stayed = !scene.clip().has_value();
	scene.on_model_changed(only(Dirty::CurrentClip));
	const std::optional<deluge::project::ClipAddress> want = deluge::project::ClipAddress{.clip_id = f.clip->id()};
	return stayed && scene.clip() == want;
}

} // namespace

// clang-format off
describe current_clip_follow("scenes: the clip views follow the current clip", $ {
	it("the instrument clip view opens on it", _ {
		expect(follows(deluge::ui::scenes::instrument_clip::instrument_clip_scene())).to_be_true();
	});

	it("the automation view opens on it", _ {
		expect(follows(deluge::ui::scenes::automation::automation_scene())).to_be_true();
	});

	it("the keyboard opens on it", _ {
		expect(follows(deluge::ui::scenes::keyboard::keyboard_scene())).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(current_clip_follow_spec, current_clip_follow)
