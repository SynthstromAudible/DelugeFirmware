/// @file
/// @brief The arranger's track audition and its switches to the other roots through the host, by track and clip id, on
///        the arranged song with the arranger the root: the audition drum a kit sounds, the rename scene on a track's
///        name, the session holding a clip handed over from the arranger, and the way into a clip from its instance.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_host/track_audition.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/session_root.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/topology_snapshot.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/setting_group.h"
#include "support/note_edit_rig.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/session/session_scene.h"

#include "support/arranger_rig.h"
#include "support/differential/differential.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"
#include "definitions_cxx.hpp"
#include "project/clip_address.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/note_address.h"
#include "project/setting_group.h"
#include "support/spec_main.h"
#include "ui/scenes/bind/ports/ports.h"
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ar = deluge::ui::test::arranger;
namespace diff = deluge::ui::test::differential;
namespace spec = deluge::ui::scenes::spec;
using deluge::project::ClipAddress;

namespace {

/// @brief The kit (track 1) given a second sound drum, which becomes its selected drum, and its first drum named
///        SNAR: the selected drum and the SNAR row are different drums.
void kit_with_snare() {
	auto* const kit = static_cast<Kit*>(currentSong->getOutputFromIndex(1));
	auto* const clip = static_cast<InstrumentClip*>(kit->getActiveClip());
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		kit->drum_at(0)->setName("SNAR");
	}
	spec::SongFixture fixture{.song = currentSong, .clip = clip, .instrument = kit};
	(void)spec::add_drum<SoundDrum>(fixture);
	deluge::model::clip_writes::adopt_all(*currentSong);
	deluge::bridge::refresh_topology(*currentSong);
}

/// @brief Which of the kit's two drums are auditioned: "SNAR on, selected off" and the like.
std::string kit_auditions() {
	const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
	return std::format("SNAR {}, selected {}", kit->drum_at(0)->auditioned ? "on" : "off",
	                   kit->drum_at(1)->auditioned ? "on" : "off");
}

/// @brief The synth (track 0) named @p name through the model's track record, as the rename scene writes it: the
///        rig names its tracks on the engine's outputs alone.
/// @return Whether the write was taken.
bool name_synth(std::string_view name) {
	namespace bind = deluge::ui::scenes::bind;
	bind::Addresses where{};
	where.track = deluge::project::TrackAddress{.output_id = std::to_underlying(ar::track(0))};
	const bind::Target row{
	    .kind = bind::Target::Kind::MODEL, .path = "name", .group = deluge::project::SettingGroupId::TRACK};
	const bind::Ports& ports = deluge::gui::shell_host::host_ports();
	return ports.writes != nullptr && ports.writes->write_text(row, where, name);
}

/// @brief The root and the current UI, by letter (`note_edit::ui_letter`: `s` the session, `i` the instrument clip
///        view, `m` the guest).
std::string roots() {
	return std::format("root {} ui {}", deluge::ui::test::note_edit::ui_letter(getRootUI()),
	                   deluge::ui::test::note_edit::ui_letter(getCurrentUI()));
}

/// @brief The arranger opened on the arranged song, @p prepare run on it first, and its first frame read.
void enter_arranger(ar::ShimSide& live, void (*prepare)() = nullptr) {
	live.prepare = prepare;
	live.enter();
	(void)live.frame(diff::kFirstFrameMs);
}

} // namespace

// clang-format off
describe arranger_root_views("scenes/arranger the arranger's audition and root switches through the host, by id", $ {
	it("sounds the kit's SNAR row, not its selected drum, and ends it", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		enter_arranger(live, kit_with_snare);
		expect(kit_auditions()).to_equal(std::string{"SNAR off, selected off"});
		deluge::gui::shell_host::track_audition().begin_audition(ar::track(1));
		expect(kit_auditions()).to_equal(std::string{"SNAR on, selected off"});
		deluge::gui::shell_host::track_audition().end_audition(ar::track(1));
		expect(kit_auditions()).to_equal(std::string{"SNAR off, selected off"});
	});

	it("sounds nothing while the song plays", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		live.playing = true;
		enter_arranger(live, kit_with_snare);
		deluge::gui::shell_host::track_audition().begin_audition(ar::track(1));
		expect(kit_auditions()).to_equal(std::string{"SNAR off, selected off"});
	});

	it("opens the rename scene on the synth's name, its target the track", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		enter_arranger(live);
		expect(std::format("named {}: {}", name_synth("LEAD"), currentSong->getOutputFromIndex(0)->name.c_str()))
		    .to_equal(std::string{"named true: LEAD"});
		deluge::gui::shell_host::root_views().open_track_name(ar::track(0));
		deluge::gui::shell_host::dispatchRootViewOpens();
		namespace rename = deluge::ui::scenes::rename;
		auto& stack = shellHostUI.shell().stack();
		const int32_t top = stack.has_input_scene() ? static_cast<int32_t>(stack.input_top().kind()) : -1;
		expect(std::format("{}, top scene {}, target {}, text '{}'", roots(), top,
		                   static_cast<int32_t>(rename::rename_scene().target_id()), rename::rename_scene().entered_text()))
		    .to_equal(std::format("root a ui m, top scene {}, target {}, text '{}'",
		                          static_cast<int32_t>(rename::kRenameSceneKind),
		                          static_cast<int32_t>(rename::TargetId::Output), "LEAD"));
	});

	it("opens no rename on a CV track, which has no name to edit", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		enter_arranger(live);
		deluge::gui::shell_host::root_views().open_track_name(ar::track(3));
		deluge::gui::shell_host::dispatchRootViewOpens();
		expect(roots()).to_equal(std::string{"root a ui a"});
	});

	it("makes the session the root, holding the clip handed over at the pad pressed", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		enter_arranger(live);
		const ClipAddress clip{.clip_id = std::to_underlying(ar::session_clip(2))};
		const int32_t row = 2 - currentSong->persistentView.songViewYScroll;
		deluge::gui::shell_host::root_views().to_session_holding(clip, 3, 5);
		deluge::gui::shell_host::dispatchRootViewOpens();
		const auto& held = deluge::ui::scenes::session::session_scene().held_clip();
		const std::string holding =
		    held ? std::format("clip {} at ({}, {}) on row {}, release acts {}", held->clip.clip_id, held->x, held->y,
		                       held->clip_row(), held->release_acts)
		         : std::string{"nothing"};
		expect(roots() + ", holding " + holding)
		    .to_equal(std::format("root s ui s, holding clip {} at (3, 5) on row {}, release acts false", clip.clip_id,
		                          row));
	});

	it("makes the session the root with the clip view's zoom and scroll put back", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		enter_arranger(live);
		auto& persistent = currentSong->persistentView;
		persistent.xZoomForReturnToSongView = 48;
		persistent.xScrollForReturnToSongView = 96;
		deluge::gui::shell_host::root_views().to_session();
		deluge::gui::shell_host::dispatchRootViewOpens();
		expect(std::format("{}, zoom {} scroll {}", roots(), persistent.xZoom[NAVIGATION_CLIP],
		                   persistent.xScroll[NAVIGATION_CLIP]))
		    .to_equal(std::string{"root s ui s, zoom 48 scroll 96"});
	});

	it("enters the synth's arrangement-only clip from its instance, the instrument clip view the root after the "
	   "explode", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		enter_arranger(live);
		const deluge::model::InstanceView white = ar::instances(0)[1];
		const ClipAddress clip{.clip_id = white.clip->id()};
		deluge::gui::shell_host::root_views().into_clip(clip, 9, 0, white.pos);
		deluge::gui::shell_host::dispatchRootViewOpens();
		(void)live.frame(diff::kFirstFrameMs + 400);
		expect(std::format("{}, current c{} entered from {}", roots(), currentSong->getCurrentClip()->id(),
		                   currentSong->persistentView.lastClipInstanceEnteredStartPos))
		    .to_equal(std::format("root i ui i, current c{} entered from {}", clip.clip_id, 8 * ar::bar()));
	});
});
// clang-format on

DELUGE_SPEC(arranger_root_views_spec, arranger_root_views)
