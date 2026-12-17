/// @file
/// @brief The clip view's drum stem export through its root view on the firmware's shell: RECORD with SAVE held on a
///        kit clip starts it, as `main`'s `InstrumentClipView::buttonAction` does, and BACK while an export runs offers
///        its cancel. The export and the views it would open are recorded, not run.

#include "gui/ui/shell_host/host_ports.h"
#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "fakes.h"

#include "playback/playback_handler.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "ui/shell/profile.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
namespace bind = deluge::ui::scenes::bind;

using deluge::ui::shell::ButtonId;

namespace {

/// @brief Feeds @p steps to @p side, a millisecond apart plus each step's wait.
void feed(diff::Side& side, const cn::Steps& steps, uint32_t& at) {
	for (const diff::Step& step : steps.s) {
		at += 1;
		side.feed(step, at);
		at += step.wait_ms;
	}
}

/// @brief The live clip view on a song of @p kind, its scene on the host's ports with the song actions, the views it
///        opens and the audio facts recorded.
struct ExportRig {
	ne::Rig rig;
	cn::LiveSide live;
	bind::test::RecordingSongActions actions;
	bind::test::RecordingRootViews views;
	bind::test::FakeAudioFacts audio;
	bind::Ports ports = deluge::gui::shell_host::host_ports();
	uint32_t at = diff::kFirstFrameMs;

	ExportRig(ne::SongKind kind, ic::SongKind song) : rig{kind}, live{configured(rig, song)} {
		live.enter();
		ports.song_actions = &actions;
		ports.root_views = &views;
		ports.audio = &audio;
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&ports);
	}
	/// @brief @p rig configured as @p song, for the live side built on it.
	static ne::Rig& configured(ne::Rig& rig, ic::SongKind song) {
		ic::configure(rig, song, false);
		return rig;
	}
	ExportRig(const ExportRig&) = delete;
	ExportRig& operator=(const ExportRig&) = delete;
	~ExportRig() {
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&deluge::gui::shell_host::host_ports());
	}
};

} // namespace

// clang-format off
describe drum_stem_export("the clip view's drum stem export", $ {
		it("starts from RECORD with SAVE held on a kit clip", _ {
			ExportRig r{ne::SongKind::KIT, ic::SongKind::KIT};
			feed(r.live, cn::Steps{}.hold(ButtonId::Save).tap(ButtonId::Record), r.at);
			expect(r.actions.drum_stem_exports).to_equal(1);
			expect(playbackHandler.recording).to_equal(RecordingMode::OFF, "RECORD started no recording");
		});

		it("takes RECORD with SAVE held on a synth clip and starts nothing", _ {
			ExportRig r{ne::SongKind::SYNTH, ic::SongKind::SYNTH};
			feed(r.live, cn::Steps{}.hold(ButtonId::Save).tap(ButtonId::Record), r.at);
			expect(r.actions.drum_stem_exports).to_equal(0);
			expect(playbackHandler.recording).to_equal(RecordingMode::OFF, "RECORD started no recording");
		});

		it("offers the export's cancel on BACK while one runs", _ {
			ExportRig r{ne::SongKind::KIT, ic::SongKind::KIT};
			r.audio.export_progress = bind::StemExportProgress{.done = 0, .total = 4, .mixdown = false};
			feed(r.live, cn::Steps{}.tap(ButtonId::Back), r.at);
			expect(r.views.calls).to_contain(std::string{"stem export cancel"});
		});
});
// clang-format on

DELUGE_SPEC(drum_stem_export_spec, drum_stem_export)
