#include "gui/menu_item/sample/utils.h"

#include "processing/sound/sound.h"
#include "processing/source.h"

#include "processing/sound/synth_mode_traits.h"
#include <model/clip/audio_clip.h>
#include <model/song/song.h>

namespace deluge::gui {

bool isSampleModeSample(ModControllableAudio* modControllable, int32_t whichThing) {
	const auto sound = static_cast<Sound*>(modControllable);
	Source& source = sound->sources[whichThing];

	return synth_mode::allowsSampleOscillators(sound->synthMode) && source.oscType == OscType::SAMPLE
	       && source.hasAtLeastOneAudioFileLoaded();
}

SampleControls& getCurrentSampleControls(int32_t whichThing) {
	if (AudioClip* audioClip = getCurrentAudioClip(); audioClip != nullptr) {
		return audioClip->sampleControls;
	}

	Source& source = soundEditor.currentSound->sources[whichThing];
	return source.sampleControls;
}

} // namespace deluge::gui
