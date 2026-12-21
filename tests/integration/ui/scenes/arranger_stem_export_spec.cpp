/// @file
/// @brief The arranger's rows after a stem export: the export puts the arrangement's scroll back at the top, and the
///        scene reads its rows again from the export's end, which it sees as the export's progress going away.

#include "gui/ui/shell_host/host_ports.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include "support/arranger_rig.h"

#include "fakes.h"

#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/ports.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ar = deluge::ui::test::arranger;
namespace bind = deluge::ui::scenes::bind;

namespace {

/// @brief What a row shows, as a track id or none.
[[nodiscard]] std::optional<deluge::project::TrackId> row_track(uint8_t y) {
	return deluge::ui::scenes::arranger::arranger_scene().rows()[y];
}

/// @brief The scene on the host's ports with an audio fact an example sets, put back at its end.
struct ExportPorts {
	bind::test::FakeAudioFacts audio;
	bind::Ports ports = deluge::gui::shell_host::host_ports();
	ExportPorts() {
		ports.audio = &audio;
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
});
// clang-format on

DELUGE_SPEC(arranger_stem_export_spec, arranger_stem_export)
