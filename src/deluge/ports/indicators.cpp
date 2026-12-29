#include "ui/scenes/bind/ports/indicators.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_runtime.h"
#include "ports/indicators.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/services/mod_knobs.h"

namespace deluge::ports {
namespace {

/// The buttons' indicators: a type change's LEDs on the shell's knobs.
class HostIndicators final : public deluge::ui::scenes::bind::Indicators {
public:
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
