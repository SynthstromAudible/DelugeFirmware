#include "fake_control_surface.h"

#include "libdeluge/abi.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/display.h"
#include "libdeluge/signals.h"
#include "libdeluge/types.h"

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace fake_control_surface {

std::vector<LedWrite> led_writes;
std::vector<IndicatorWrite> indicator_writes;
int control_flushes = 0;
std::vector<PadFlash> pad_flashes;
uint32_t pad_output_space = 1u << 20;

} // namespace fake_control_surface

// ---------------------------------------------------------------------------
// The libdeluge control-surface boundary, which this suite links no BSP for.
// ---------------------------------------------------------------------------
extern "C" {

uint32_t deluge_control_pad_output_space(void) DELUGE_NOEXCEPT {
	return fake_control_surface::pad_output_space;
}

void deluge_control_set_indicator(uint8_t which, const uint8_t* levels, uint8_t count) DELUGE_NOEXCEPT {
	fake_control_surface::IndicatorWrite w{which, {}, count};
	for (uint8_t i = 0; i < count && i < 4; i++) {
		w.levels[i] = levels[i];
	}
	fake_control_surface::indicator_writes.push_back(w);
}

void deluge_control_flash_pad(uint8_t idx) DELUGE_NOEXCEPT {
	fake_control_surface::pad_flashes.push_back(fake_control_surface::PadFlash{idx, 0});
}

void deluge_control_flash_pad_colour(uint8_t idx, int32_t colour_idx) DELUGE_NOEXCEPT {
	fake_control_surface::pad_flashes.push_back(fake_control_surface::PadFlash{idx, colour_idx});
}

void deluge_control_flush(void) DELUGE_NOEXCEPT {
	fake_control_surface::control_flushes++;
}

void deluge_control_set_led(uint8_t led, bool on) DELUGE_NOEXCEPT {
	fake_control_surface::led_writes.push_back(fake_control_surface::LedWrite{led, on});
}

// The rest of `shell::BoardSurfaceSet`'s boundary. Nothing in this suite asserts on these.
void deluge_control_set_pad_columns(uint8_t /*idx*/, const DelugeColour* /*colours*/,
                                    uint8_t /*count*/) DELUGE_NOEXCEPT {
}

void deluge_signal_write(DelugeSignal /*signal*/, bool /*on*/) DELUGE_NOEXCEPT {
}

DelugeStatus deluge_display_blit_oled_n(uint8_t /*index*/, const uint8_t* /*pixels*/, uint16_t /*width*/,
                                        uint16_t /*height*/) DELUGE_NOEXCEPT {
	return DELUGE_OK;
}

bool deluge_display_busy_n(uint8_t /*index*/) DELUGE_NOEXCEPT {
	return false;
}

} // extern "C"

namespace fake_control_surface {

void reset() {
	led_writes.clear();
	pad_flashes.clear();
	indicator_writes.clear();
	control_flushes = 0;
	pad_output_space = 1u << 20;
}

} // namespace fake_control_surface
