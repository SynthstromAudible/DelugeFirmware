#include "ui/scenes/bind/ports/indicators.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_runtime.h"
#include "hid/led/pad_leds.h"
#include "ports/indicators.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/services/mod_knobs.h"

namespace deluge::ports {
namespace {

/// The pads' and buttons' indicators: the tick squares through `PadLEDs`, a type change's LEDs on the shell's knobs.
class HostIndicators final : public deluge::ui::scenes::bind::Indicators {
public:
	void clear_tick_squares() override { PadLEDs::clearTickSquares(true); }

	void show_output_type(const deluge::ui::scenes::bind::OutputTypeLeds& leds) override {
		deluge::gui::ui::sharedModKnobs().show_output_type(leds);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
};

} // namespace

deluge::ui::scenes::bind::Indicators& indicators() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostIndicators host;
	return host;
}

} // namespace deluge::ports
