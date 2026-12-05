/// @file
/// @brief A new clip's and row's colour: a hash of the song's colour seed and its key
///        (`project::colour_offset_for`), whatever random draws came before.

#include "support/session_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "project/colour_key.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "util/colour_seed.h"
#include "util/synth_noise.h"

#include "cppspec.hpp"

#include <cstdint>
#include <optional>

#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
namespace project = deluge::project;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::ClipPlace;

namespace {

/// @brief A new MIDI clip at the top of the session, through the host's session edits; null when refused.
Clip* new_clip() {
	const auto made = deluge::gui::shell_host::session_edits().create_clip(TrackKind::MIDI_OUT, ClipPlace{.row = -1});
	if (!made) {
		return nullptr;
	}
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->id() == made->clip_id) {
			return clip;
		}
	}
	return nullptr;
}

/// @brief The colour a new clip with @p clip's id takes under @p seed.
int16_t derived(uint32_t seed, const Clip& clip) {
	return project::colour_offset_for(seed, project::ClipColourKey{project::ClipId{clip.id()}},
	                                  project::kClipColourMax);
}

} // namespace

// clang-format off
describe colour_derivation("a new clip's and row's colour from the song's seed and its key", $ {
	it("colours a new session clip by its id", _ {
		ss::Rig rig{ss::SongKind::Boot};
		Clip* clip = new_clip();
		expect(clip).not_().to_equal(nullptr);
		expect(clip->colourOffset()).to_equal(derived(currentSong->colour_seed(), *clip));
	});

	it("ignores draws from the audio noise between gestures", _ {
		ss::Rig rig{ss::SongKind::Boot};
		for (int i = 0; i < 1000; ++i) {
			(void)deluge::synth_noise.next();
		}
		Clip* clip = new_clip();
		expect(clip).not_().to_equal(nullptr);
		expect(clip->colourOffset()).to_equal(derived(currentSong->colour_seed(), *clip));
	});

	it("follows a pinned seed", _ {
		ss::Rig rig{ss::SongKind::Boot};
		const uint32_t before = currentSong->colour_seed();
		deluge_seed_colours(7);
		Clip* clip = new_clip();
		deluge::pin_colour_seed(std::nullopt);
		currentSong->set_colour_seed(before);
		expect(clip).not_().to_equal(nullptr);
		expect(clip->colourOffset()).to_equal(derived(7, *clip));
	});
});
// clang-format on

DELUGE_SPEC(colour_derivation_spec, colour_derivation)
