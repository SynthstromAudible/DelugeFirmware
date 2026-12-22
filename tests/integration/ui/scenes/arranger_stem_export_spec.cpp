/// @file
/// @brief The arranger's rows after a stem export: the export puts the arrangement's scroll back at the top, and the
///        scene reads its rows again from the export's end, which it sees as the export's progress going away.

#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/host_ports.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"

#include "fakes.h"

#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/shell/profile.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ar = deluge::ui::test::arranger;
namespace bind = deluge::ui::scenes::bind;
namespace ab = deluge::ui::test::arranger_behaviour;
using deluge::ui::shell::ButtonId;

namespace {

/// @brief What a row shows, as a track id or none.
[[nodiscard]] std::optional<deluge::project::TrackId> row_track(uint8_t y) {
	return deluge::ui::scenes::arranger::arranger_scene().rows()[y];
}

/// @brief The scene on the host's ports with an audio fact an example sets, put back at its end.
struct ExportPorts {
	bind::test::FakeAudioFacts audio;
	bind::test::RecordingSongActions actions;
	bind::Ports ports = deluge::gui::shell_host::host_ports();
	ExportPorts() {
		ports.audio = &audio;
		ports.song_actions = &actions;
		deluge::ui::scenes::arranger::arranger_scene().set_ports(&ports);
	}
	ExportPorts(const ExportPorts&) = delete;
	ExportPorts& operator=(const ExportPorts&) = delete;
	~ExportPorts() { deluge::ui::scenes::arranger::arranger_scene().set_ports(&deluge::gui::shell_host::host_ports()); }
};

} // namespace

// clang-format off
describe arranger_stem_export("scenes/arranger: after a stem export", $ {
	it("reads its rows again from the scroll the export left, when the export ends", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		ExportPorts p;
		auto& scene = deluge::ui::scenes::arranger::arranger_scene();
		// The arrangement scrolled down two rows, as the user left it before the export.
		currentSong->persistentView.arrangementYScroll = -2;
		scene.navigation_restored();
		expect(row_track(0)).to_equal(std::optional<deluge::project::TrackId>{}, "scrolled away from the first track");

		p.audio.export_progress = bind::StemExportProgress{.done = 0, .total = 6, .mixdown = false};
		scene.on_model_changed({});
		// The export's end: the scroll at the top left, the progress gone.
		currentSong->persistentView.arrangementYScroll = 0;
		p.audio.export_progress.reset();
		scene.on_model_changed({});
		expect(row_track(0)).to_equal(std::optional{ar::track(0)}, "the first track is back on the first row");
	});

	it("ends the SAVE hold when SAVE and RECORD start the export, so the release opens no save browser", _ {
		using deluge::ui::scenes::services::GlobalControls;
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		ExportPorts p;
		GlobalControls& controls = deluge::gui::ui::sharedGlobalControls();
		const uint32_t opened_before = controls.song_opens(GlobalControls::SongOpen::SaveSong);
		ab::Hand hand{side};
		hand.press(ButtonId::Save);
		hand.tap(ButtonId::Record);
		expect(p.actions.stem_exports).to_equal(1, "RECORD with SAVE held started the export");
		// The export is under way: the arranger takes every button but BACK from here.
		p.audio.export_progress = bind::StemExportProgress{.done = 0, .total = 6, .mixdown = false};
		hand.wait(50);
		hand.release(ButtonId::Save);
		const uint32_t opened = controls.song_opens(GlobalControls::SongOpen::SaveSong) - opened_before;
		expect(opened).to_equal(uint32_t(0), "a short SAVE release after the export started opened no browser");
		expect(static_cast<int>(controls.holding_save())).to_equal(0, "the hold is over");
	});
});
// clang-format on

DELUGE_SPEC(arranger_stem_export_spec, arranger_stem_export)
