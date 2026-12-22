// The sample browser's preview: a request is only recorded and the next tick starts its load (a later
// request replaces it first, and only the file being started is recorded as the last loaded); a cancel drops the
// request and moves the generation; the preview's volume is the target sound's, with the song's and a kit's output
// stages folded in. A spec process never runs the loader's tasks, so no load here ends: a load's landing, its sound and
// a superseded load that never lands are pinned through the browser by audio-load-ab and the sample-claim scenario's
// supersede legs.

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/lane_owner.h"
#include "modulation/params/param.h"
#include "processing/players/playing_value.h"
#include "storage/browse/sample_preview.h"
#include "support/param_values.h"

#include "model/clip/instrument_clip.h"
#include "model/fx/output_stage_gain.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "util/outcome.h"
#include "util/volume_param_gain.h"

#include "support/card_access.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include "model/model_stack.h"
#include "processing/players/player_commands.h"

#include <cstdint>
#include <string>

#include "support/test_paths.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::storage::browse::PreviewSound;
using deluge::storage::browse::SamplePreviewer;

namespace {

const std::string kCard = (deluge::test::repo_root() / "tests/fixtures/scenes_spec/browser_scene").string();

Sound* sound_of(const deluge::ui::scenes::spec::SongFixture& f) {
	return deluge::model::effects_owner_of(deluge::model::owner_of(*f.instrument))->sound;
}

/// The song's volume stage at the fixture song's volume, as the preview folds it in.
int32_t song_stage(const deluge::ui::scenes::spec::SongFixture& f) {
	const int32_t volume = deluge::players::shownValue(*f.song->paramManager.getUnpatchedParamSet(),
	                                                   deluge::modulation::params::UNPATCHED_VOLUME);
	return multiplyGainPos(volumeParamToGainPos(volume), songOutputStageGainPos());
}

} // namespace

// clang-format off
describe sample_preview_spec_body("gui/ui/browser SamplePreviewer", ${
	it("records only the file whose load starts, so a later request replaces an earlier one", _ {
		deluge::ui::scenes::spec::SdRoot card(kCard);
		std::string last;
		SamplePreviewer previewer(&last);
		previewer.request("SAMPLES/SNARE.WAV", 1);
		previewer.request("SAMPLES/TOM.WAV", -1);
		expect(previewer.pending()).to_be_true();
		expect(last.empty()).to_be_true();
		const uint32_t before = previewer.generation();
		(void)previewer.tick(PreviewSound{});
		expect(last).to_equal(std::string{"SAMPLES/TOM.WAV"});
		expect(previewer.generation()).to_equal(before + 1);
		previewer.cancel();
		AudioEngine::stopAnyPreviewing();
	});

	it("cancel drops a pending request and moves the generation", _ {
		std::string last;
		SamplePreviewer previewer(&last);
		previewer.request("SAMPLES/SNARE.WAV", 0);
		const uint32_t before = previewer.generation();
		previewer.cancel();
		expect(previewer.pending()).to_be_false();
		expect(previewer.generation()).to_equal(before + 1);
		expect(previewer.tick(PreviewSound{}).has_value()).to_be_false();
		expect(last.empty()).to_be_true();
	});

	it("matches the target sound's volume with the song's volume stage folded in", _ {
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		Sound* sound = sound_of(fx);
		ParamManagerForTimeline* manager = &fx.clip->paramManager;
		setValueForTest(*manager->getPatchedParamSet(), deluge::modulation::params::GLOBAL_VOLUME_POST_FX, 123456789);
		setValueForTest(*manager->getPatchedParamSet(), deluge::modulation::params::LOCAL_VOLUME, -98765432);
		const AudioEngine::PreviewVolume volume =
		    deluge::storage::browse::targetPreviewVolume(PreviewSound{.sound = sound, .params = manager});
		const VolumeParamGain local = applyGainToVolumeParam(-98765432, song_stage(fx));
		expect(volume.localVolume).to_equal(local.param);
		expect(volume.volumePostFX).to_equal(applyGainToVolumeParam(123456789, local.remainingGainPos).param);
		expect(volume.localVolume).not_().to_equal(-98765432);
	});

	it("matches what the target's player plays, not its model's base", _ {
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		fx.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, fx.song, fx.clip)); // its player binds
		Sound* sound = sound_of(fx);
		ParamManagerForTimeline* manager = &fx.clip->paramManager;
		PatchedParamSet& patched = *manager->getPatchedParamSet();
		namespace params = deluge::modulation::params;
		// The player plays these; the model holds others
		deluge::players::postPlayed(patched, params::GLOBAL_VOLUME_POST_FX,
		                            deluge::players::PlayerCommand::Kind::TEMPORARY, 123456789);
		deluge::players::postPlayed(patched, params::LOCAL_VOLUME, deluge::players::PlayerCommand::Kind::TEMPORARY,
		                            -98765432);
		const AudioEngine::PreviewVolume volume =
		    deluge::storage::browse::targetPreviewVolume(PreviewSound{.sound = sound, .params = manager});
		const VolumeParamGain local = applyGainToVolumeParam(-98765432, song_stage(fx));
		expect(volume.localVolume).to_equal(local.param);
		expect(volume.volumePostFX).to_equal(applyGainToVolumeParam(123456789, local.remainingGainPos).param);
	});

	it("follows the song's volume knob", _ {
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		Sound* sound = sound_of(fx);
		ParamManagerForTimeline* manager = &fx.clip->paramManager;
		const int32_t neutral =
		    deluge::storage::browse::targetPreviewVolume(PreviewSound{.sound = sound, .params = manager}).localVolume;
		setValueForTest(*fx.song->paramManager.getUnpatchedParamSet(), deluge::modulation::params::UNPATCHED_VOLUME,
		                -536870912);
		const int32_t lowered =
		    deluge::storage::browse::targetPreviewVolume(PreviewSound{.sound = sound, .params = manager}).localVolume;
		expect(lowered).to_be_less_than(neutral);
	});

	it("folds a kit's output stage in after the song's", _ {
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_kit_song();
		SoundDrum* drum = deluge::ui::scenes::spec::add_drum<SoundDrum>(fx);
		ParamManagerForTimeline* manager = &fx.clip->getNoteRowForDrum(drum)->paramManager;
		const int32_t local =
		    deluge::players::shownValue(*manager->getPatchedParamSet(), deluge::modulation::params::LOCAL_VOLUME);
		const int32_t kitVolume =
		    deluge::players::shownValue(*fx.clip->paramManager.getUnpatchedParamSet(),
		                                deluge::modulation::params::UNPATCHED_VOLUME);
		const int32_t stages =
		    multiplyGainPos(song_stage(fx), multiplyGainPos(volumeParamToGainPos(kitVolume), kitOutputStageGainPos()));
		const AudioEngine::PreviewVolume volume = deluge::storage::browse::targetPreviewVolume(
		    PreviewSound{.sound = drum, .params = manager, .kit = true, .clip = fx.clip});
		expect(volume.localVolume).to_equal(applyGainToVolumeParam(local, stages).param);
	});

	it("shows a preview's failure as its error", _ {
		deluge::ui::scenes::spec::PopupCapture capture;
		deluge::outcome::failed(Error::SD_CARD, deluge::base::notify::Where::Preview);
		uitest::present_outcomes();
		expect(capture.seen_text()).to_equal("error: " + std::to_string(static_cast<int>(Error::SD_CARD)) + "\n");
	});

	it("is neutral with no sound", _ {
		const AudioEngine::PreviewVolume none = deluge::storage::browse::targetPreviewVolume(PreviewSound{});
		const AudioEngine::PreviewVolume neutral = AudioEngine::PreviewVolume::neutral();
		expect(none.volumePostFX).to_equal(neutral.volumePostFX);
		expect(none.localVolume).to_equal(neutral.localVolume);
	});
});

// clang-format on
DELUGE_SPEC(sample_preview_spec, sample_preview_spec_body)
