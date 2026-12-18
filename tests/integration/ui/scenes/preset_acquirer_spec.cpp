/// @file
/// @brief The preset acquirer on its own: a gesture's acquisition runs its walk and load and then its follow-up, is
///        counted once its walk is queued, and asks for nothing for an instrument that is no longer one of the song's
///        live outputs. On `tests/fixtures/card-preset-load.card`.

#include "definitions_cxx.hpp"
#include "model/project_bridge/param_held.h"
#include "storage/preset_acquisition.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_acquirer.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::gui::PresetAcquirer;
using deluge::gui::presetAcquirer;
using deluge::storage::PresetConsumer;
using deluge::storage::PresetRequest;

/// @brief Run the instrument load's job until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::gui::instrumentLoad.inFlight(); ++i) {
		deluge::gui::instrumentLoad.routine();
	}
}

/// @brief A synth song on SYNTHS/SYNT000, current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	Scope() {
		fx::write_load_presets();
		song.instrument->name = "SYNT000";
		song.instrument->dirPath = "SYNTHS";
		fx::activate(song);
		fx::make_current(song.song);
	}
	~Scope() { fx::make_current(saved); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	/// @return The clip view's step to the next preset, on the browsed clip.
	[[nodiscard]] PresetRequest next_preset() const {
		return {.consumer = PresetConsumer::ViewNavigateClipPreset,
		        .offset = 1,
		        .clip = song.clip,
		        .oldInstrument = song.instrument};
	}
};

} // namespace

// clang-format off
describe preset_acquirer("the preset acquirer", $ {
	it("runs a step to the next preset: the walk lands on it, the clip takes it, and the run is counted", _ {
		Scope scope;
		const int32_t runs = PresetAcquirer::acquisitionsRun();
		expect(presetAcquirer.dispatch(scope.next_preset())).to_be_true();
		run_out();
		expect(presetAcquirer.inFlight()).to_be_false();
		expect(PresetAcquirer::acquisitionsRun()).to_equal(runs + 1);
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT001"});
	});

	it("asks for nothing for an instrument that is not one of the song's live outputs (a hibernating one)", _ {
		Scope scope;
		ParamManagerForTimeline params;
		auto* stray = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		stray->dirPath = "SYNTHS";
		stray->name = "SYNT000";
		stray->setupAsDefaultSynth(&params);
		deluge::bridge::hold_params(stray, nullptr, &params, true);
		scope.song.song->addOutput(stray);
		scope.song.song->moveInstrumentToHibernationList(stray);
		expect(PresetAcquirer::isStillLive(stray)).to_be_false();
		expect(PresetAcquirer::isStillLive(scope.song.instrument)).to_be_true();
		const int32_t runs = PresetAcquirer::acquisitionsRun();
		PresetRequest request = scope.next_preset();
		request.oldInstrument = stray;
		expect(presetAcquirer.dispatch(request)).to_be_true();
		run_out();
		expect(PresetAcquirer::acquisitionsRun()).to_equal(runs);
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT000"});
	});

});
// clang-format on

DELUGE_SPEC(preset_acquirer_spec, preset_acquirer)
