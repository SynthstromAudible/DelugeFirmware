#include "gui/ui/shell_host/output_blink.h"
#include "definitions_cxx.hpp"
#include "hid/led/indicator_leds.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"

#include <utility>

namespace deluge::gui::shell_host {

void blink_output_type(OutputType type, const ::Clip* clip) {
	using indicator_leds::LED;
	for (const auto& [kind, led] : {std::pair{OutputType::SYNTH, LED::SYNTH}, std::pair{OutputType::KIT, LED::KIT},
	                                std::pair{OutputType::MIDI_OUT, LED::MIDI}, std::pair{OutputType::CV, LED::CV}}) {
		if (kind == type) {
			indicator_leds::blinkLed(led);
		}
		else {
			indicator_leds::setLedState(led, false);
		}
	}
	const auto* const instrument_clip =
	    clip != nullptr && clip->type == ClipType::INSTRUMENT ? static_cast<const InstrumentClip*>(clip) : nullptr;
	indicator_leds::setLedState(LED::KEYBOARD, instrument_clip != nullptr && instrument_clip->onKeyboardScreen);
	indicator_leds::setLedState(LED::SCALE_MODE, instrument_clip != nullptr && instrument_clip->inScaleMode
	                                                 && instrument_clip->output->type != OutputType::KIT);
	indicator_leds::setLedState(LED::CROSS_SCREEN_EDIT, instrument_clip != nullptr && instrument_clip->wrapEditing);
}

} // namespace deluge::gui::shell_host
