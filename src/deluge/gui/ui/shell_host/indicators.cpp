#include "ui/scenes/bind/ports/indicators.h"
#include "gui/ui/shell_host/indicators.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/indicators.h"

namespace deluge::gui::shell_host {
namespace {

/// The pads' and buttons' indicators, through `PadLEDs` and `indicator_leds`: the Indicators port's presenter.
class HostIndicators final : public deluge::ui::scenes::bind::Indicators {
public:
	void clear_tick_squares() override { PadLEDs::clearTickSquares(true); }

	void show_output_type(const deluge::ui::scenes::bind::OutputTypeLeds& leds) override {
		using deluge::project::TrackKind;
		using indicator_leds::LED;
		for (const auto& [kind, led] : {std::pair{TrackKind::SYNTH, LED::SYNTH}, std::pair{TrackKind::KIT, LED::KIT},
		                                std::pair{TrackKind::MIDI_OUT, LED::MIDI}, std::pair{TrackKind::CV, LED::CV}}) {
			if (leds.blink == kind) {
				indicator_leds::blinkLed(led);
			}
			else {
				indicator_leds::setLedState(led, false);
			}
		}
		indicator_leds::setLedState(LED::KEYBOARD, leds.keyboard);
		indicator_leds::setLedState(LED::SCALE_MODE, leds.scale);
		indicator_leds::setLedState(LED::CROSS_SCREEN_EDIT, leds.cross_screen);
	}
};

} // namespace

deluge::ui::scenes::bind::Indicators& indicators() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostIndicators host;
	return host;
}

} // namespace deluge::gui::shell_host
