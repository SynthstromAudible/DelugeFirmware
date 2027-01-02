/// @file
/// @brief The clip view's drum stem export through its root view on the firmware's shell: RECORD with SAVE held on a
///        kit clip starts it, as `main`'s `InstrumentClipView::buttonAction` does, and BACK while an export runs offers
///        its cancel. The export and the views it would open are recorded, not run.

#include "ports/host_ports.h"
#include "ports/shell_guest_knobs.h"
#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include "fakes.h"

#include "playback/playback_handler.h"
#include "processing/stem_export/stem_export.h"
#include "support/stem_export_run.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/services/global_controls.h"

#include <cstdint>

#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;

namespace script = deluge::ui::test::scene_steps;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
namespace bind = deluge::ui::scenes::bind;

using deluge::ui::shell::ButtonId;

namespace {

/// @brief Feeds @p steps to @p side, a millisecond apart plus each step's wait.
void feed(script::Side& side, const cn::Steps& steps, uint32_t& at) {
	for (const script::Step& step : steps.s) {
		at += 1;
		side.feed(step, at);
		at += step.wait_ms;
	}
}

/// @brief The live clip view on a song of @p kind, its scene on the host's ports with the song actions, the views it
///        opens and the audio facts recorded.
struct ExportRig {
	ne::Rig rig;
	cn::AppSide live;
	bind::test::RecordingSongActions actions;
	bind::test::RecordingRootViews views;
	bind::test::FakeAudioFacts audio;
	bind::Ports ports = deluge::ports::host_ports();
	uint32_t at = script::kFirstFrameMs;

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
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&deluge::ports::host_ports());
	}
};

/// @brief The live clip view on a kit song, on the host's own ports: RECORD with SAVE held starts a real export.
struct LiveExport {
	ne::Rig rig{ne::SongKind::KIT};
	cn::AppSide live{configured(rig)};
	deluge::ui::test::StemExportGuard guard;
	uint32_t at = script::kFirstFrameMs;

	LiveExport() { live.enter(); }
	static ne::Rig& configured(ne::Rig& rig) {
		ic::configure(rig, ic::SongKind::KIT, false);
		return rig;
	}
	LiveExport(const LiveExport&) = delete;
	LiveExport& operator=(const LiveExport&) = delete;

	/// @brief SAVE held, RECORD tapped, SAVE let go.
	void save_record() {
		feed(live, cn::Steps{}.hold(ButtonId::Save).tap(ButtonId::Record).release(ButtonId::Save), at);
	}
	/// @brief The export's job run until its playback has started, as the app loop runs it.
	static void run_until_playing() {
		for (int pass = 0; pass < 64 && playbackHandler.playbackState == 0 && stemExport.isExportInFlight(); ++pass) {
			stemExport.exportRoutine();
		}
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

		it("ends the SAVE hold when it starts, so the release opens no save browser", _ {
			using deluge::ui::scenes::services::GlobalControls;
			ExportRig r{ne::SongKind::KIT, ic::SongKind::KIT};
			GlobalControls& controls = deluge::gui::ui::sharedGlobalControls();
			const uint32_t opened_before = controls.song_opens(GlobalControls::SongOpen::SaveSong);
			feed(r.live, cn::Steps{}.hold(ButtonId::Save).tap(ButtonId::Record).wait(50).release(ButtonId::Save), r.at);
			expect(r.actions.drum_stem_exports).to_equal(1);
			const uint32_t opened = controls.song_opens(GlobalControls::SongOpen::SaveSong) - opened_before;
			expect(opened).to_equal(uint32_t(0), "a short SAVE release after the export started opened no browser");
		});

		it("offers no cancel on BACK once the export is cancelled and only tearing down", _ {
			ExportRig r{ne::SongKind::KIT, ic::SongKind::KIT};
			r.audio.export_progress = bind::StemExportProgress{.done = 1, .total = 4, .kind = bind::StemExportKind::Drums, .running = false};
			feed(r.live, cn::Steps{}.tap(ButtonId::Back), r.at);
			const auto cancels = std::ranges::count(r.views.calls, std::string{"stem export cancel"});
			expect(cancels).to_equal(0);
		});

		it("refuses RECORD with SAVE held while a cancelled export still tears down, starting no second export", _ {
			LiveExport x;
			x.save_record();
			expect(stemExport.running()).to_equal(true, "the control: the first export started");
			LiveExport::run_until_playing();
			stemExport.stopStemExportProcess();
			expect(stemExport.isExportInFlight()).to_equal(true, "cancelled, still tearing down");
			expect(playbackHandler.recording).to_equal(RecordingMode::OFF, "the cancel ended the recording");
			x.save_record();
			expect(stemExport.running()).to_equal(false, "no second export");
		});

		it("takes no SAVE hold while an export runs, so a short SAVE opens no save browser", _ {
			using deluge::ui::scenes::services::GlobalControls;
			LiveExport x;
			x.save_record();
			expect(stemExport.running()).to_equal(true, "the control: the export started");
			GlobalControls& controls = deluge::gui::ui::sharedGlobalControls();
			const uint32_t opened_before = controls.song_opens(GlobalControls::SongOpen::SaveSong);
			feed(x.live, cn::Steps{}.hold(ButtonId::Save), x.at);
			expect(controls.holding_save()).to_equal(false, "no hold while exporting");
			feed(x.live, cn::Steps{}.release(ButtonId::Save), x.at);
			const uint32_t opened = controls.song_opens(GlobalControls::SongOpen::SaveSong) - opened_before;
			expect(opened).to_equal(uint32_t(0));
		});

		it("offers the export's cancel on BACK while one runs", _ {
			ExportRig r{ne::SongKind::KIT, ic::SongKind::KIT};
			r.audio.export_progress = bind::StemExportProgress{.done = 0, .total = 4, .kind = bind::StemExportKind::Drums};
			feed(r.live, cn::Steps{}.tap(ButtonId::Back), r.at);
			expect(r.views.calls).to_contain(std::string{"stem export cancel"});
		});
});
// clang-format on

DELUGE_SPEC(drum_stem_export_spec, drum_stem_export)
