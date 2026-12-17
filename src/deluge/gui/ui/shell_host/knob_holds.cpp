#include "ui/scenes/bind/ports/knob_holds.h"
#include "gui/ui/shell_host/knob_holds.h"
#include "gui/ui/shell_host/shell_host.h"
#include "hid/encoders.h"
#include <cstddef>
#include <cstdint>

namespace deluge::gui::shell_host {
namespace {

/// The gold knobs' holds, on the board's encoders (`hid::encoders::mod0`, `mod1`).
class HostKnobHolds final : public deluge::ui::scenes::bind::KnobHolds {
public:
	void hold_at_centre(int32_t knob) override {
		if (knob == 0 || knob == 1) {
			hid::encoders::modEncoderAt(static_cast<size_t>(knob)).holdAtCenter();
		}
	}
	void release_centres() override {
		hid::encoders::mod0.clearCenterHold();
		hid::encoders::mod1.clearCenterHold();
	}
};

} // namespace

deluge::ui::scenes::bind::KnobHolds& knob_holds() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostKnobHolds host;
	return host;
}

} // namespace deluge::gui::shell_host
