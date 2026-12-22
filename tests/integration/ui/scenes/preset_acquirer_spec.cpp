/// @file
/// @brief The preset acquirer on its own: a gesture's acquisition runs its walk and load and then its follow-up, is
///        counted once its walk is queued, and asks for nothing for an instrument that is no longer one of the song's
///        live outputs. On `tests/fixtures/card-preset-load.card`.

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/engine_host.h"
#include "model/project_bridge/param_held.h"
#include "model/session/output_swaps.h"
#include "storage/load/preset_follow_ups.h"
#include "storage/preset_acquisition.h"
#include "support/outcome_capture.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_acquirer.h"
#include "storage/storage_manager.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <variant>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::storage::PresetConsumer;
using deluge::storage::PresetRequest;
using deluge::storage::load::PresetAcquirer;
using deluge::storage::load::presetAcquirer;

/// @brief Run the instrument load's job until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::storage::load::instrumentLoad.inFlight(); ++i) {
		deluge::storage::load::instrumentLoad.routine();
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
		        .oldInstrument = song.instrument,
		        .clip = song.clip};
	}
};

/// What the counting follow-up saw: its runs, and the name of the instrument it was handed.
int32_t g_follow_up_runs = 0;
std::string g_follow_up_saw;

/// @brief A follow-up that takes nothing: it counts its run and reads the acquired instrument, which the acquirer
///        deletes only after it returns.
void counting_follow_up(const PresetRequest& /*request*/, const deluge::storage::AcquireResult& acquired) {
	++g_follow_up_runs;
	g_follow_up_saw = acquired.instrument != nullptr ? acquired.instrument->name : std::string{};
}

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

	it("walks for an unused instrument when a clip's preset turn was made in the song view, and for one free in the session otherwise", _ {
		Scope scope;
		PresetRequest request = scope.next_preset();
		deluge::storage::AcquireWalkSpec walk;
		request.from_song_view = true;
		expect(presetAcquirer.begin(request, &walk)).to_equal(true);
		expect(static_cast<int>(walk.availability)).to_equal(static_cast<int>(Availability::INSTRUMENT_UNUSED));
		request.from_song_view = false;
		expect(presetAcquirer.begin(request, &walk)).to_equal(true);
		expect(static_cast<int>(walk.availability))
		    .to_equal(static_cast<int>(Availability::INSTRUMENT_AVAILABLE_IN_SESSION));
	});

	it("walks for an unused instrument when a clip's type change was made in the song view, and for one free in the session otherwise", _ {
		Scope scope;
		PresetRequest request{.consumer = PresetConsumer::SessionRowsChangeType,
		                      .outputType = OutputType::KIT,
		                      .oldInstrument = scope.song.instrument,
		                      .clip = scope.song.clip};
		deluge::storage::AcquireWalkSpec walk;
		request.from_song_view = true;
		expect(presetAcquirer.begin(request, &walk)).to_equal(true);
		expect(static_cast<int>(walk.availability)).to_equal(static_cast<int>(Availability::INSTRUMENT_UNUSED));
		request.from_song_view = false;
		expect(presetAcquirer.begin(request, &walk)).to_equal(true);
		expect(static_cast<int>(walk.availability))
		    .to_equal(static_cast<int>(Availability::INSTRUMENT_AVAILABLE_IN_SESSION));
	});

	it("refuses an audio clip's output turn in the song view, where the whole track moves, and takes it elsewhere", _ {
		fx::AudioSongFixture audio = fx::make_audio_clip_song();
		Song* const saved = currentSong;
		fx::make_current(audio.song);
		uitest::OutcomeCapture outcomes;
		deluge::model::output_swaps::navigate_audio_outputs(1, *audio.clip, {.ui_idle = true, .from_song_view = true});
		expect(outcomes.count(deluge::base::notify::OutcomeKind::OutputRefused)).to_equal(size_t{1});
		deluge::model::output_swaps::navigate_audio_outputs(1, *audio.clip, {.ui_idle = true, .from_song_view = false});
		expect(outcomes.count(deluge::base::notify::OutcomeKind::OutputRefused)).to_equal(size_t{1});
		fx::make_current(saved);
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

	it("runs an installed follow-up once, before the preset it did not take is deleted, and reports the arrival", _ {
		Scope scope;
		g_follow_up_runs = 0;
		g_follow_up_saw.clear();
		deluge::storage::load::set_follow_up(PresetConsumer::ArrangerNewInstrument, &counting_follow_up);
		uitest::OutcomeCapture outcomes;
		expect(presetAcquirer.dispatch({.consumer = PresetConsumer::ArrangerNewInstrument})).to_be_true();
		run_out();
		deluge::gui::shell_host::installEngineHost(); // the host's own follow-ups again
		expect(g_follow_up_runs).to_equal(1);
		expect(g_follow_up_saw).not_().to_equal(std::string{}); // read while still alive
		const auto found = std::ranges::find(outcomes.seen(), deluge::base::notify::OutcomeKind::InstrumentReplaced,
		                                     &deluge::base::notify::Outcome::kind);
		expect(outcomes.count(deluge::base::notify::OutcomeKind::InstrumentReplaced)).to_equal(size_t{1});
		const auto& replaced = std::get<deluge::base::notify::InstrumentOutcome>(found->payload);
		expect(static_cast<int>(replaced.how))
		    .to_equal(static_cast<int>(deluge::base::notify::Replacement::NewInstrument));
		uitest::present_outcomes();
	});
});
// clang-format on

DELUGE_SPEC(preset_acquirer_spec, preset_acquirer)
