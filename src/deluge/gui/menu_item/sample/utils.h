#pragma once

#include <cstdint>

class SampleControls;
class ModControllableAudio;

namespace deluge::gui {

bool isSampleModeSample(ModControllableAudio* modControllable, int32_t whichThing);
SampleControls& getCurrentSampleControls(int32_t whichThing);

} // namespace deluge::gui

using deluge::gui::getCurrentSampleControls;
using deluge::gui::isSampleModeSample;
