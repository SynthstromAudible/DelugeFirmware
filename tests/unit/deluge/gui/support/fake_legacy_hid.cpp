#include "fake_legacy_hid.h"

#include "libdeluge/abi.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/display.h"
#include "libdeluge/signals.h"
#include "libdeluge/types.h"

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace fakelegacy {

std::vector<LedWrite> led_writes;
std::vector<IndicatorWrite> indicator_writes;
int control_flushes = 0;
std::vector<PadFlash> pad_flashes;
uint32_t pad_output_space = 1u << 20;

} // namespace fakelegacy

// ---------------------------------------------------------------------------
// The libdeluge control-surface boundary, which this suite links no BSP for.
// ---------------------------------------------------------------------------
extern "C" {

uint32_t deluge_control_pad_output_space(void) DELUGE_NOEXCEPT {
	return fakelegacy::pad_output_space;
}

void deluge_control_set_indicator(uint8_t which, const uint8_t* levels, uint8_t count) DELUGE_NOEXCEPT {
	fakelegacy::IndicatorWrite w{which, {}, count};
	for (uint8_t i = 0; i < count && i < 4; i++) {
		w.levels[i] = levels[i];
	}
	fakelegacy::indicator_writes.push_back(w);
}

void deluge_control_flash_pad(uint8_t idx) DELUGE_NOEXCEPT {
	fakelegacy::pad_flashes.push_back(fakelegacy::PadFlash{idx, 0});
}

void deluge_control_flash_pad_colour(uint8_t idx, int32_t colour_idx) DELUGE_NOEXCEPT {
	fakelegacy::pad_flashes.push_back(fakelegacy::PadFlash{idx, colour_idx});
}

void deluge_control_flush(void) DELUGE_NOEXCEPT {
	fakelegacy::control_flushes++;
}

void deluge_control_set_led(uint8_t led, bool on) DELUGE_NOEXCEPT {
	fakelegacy::led_writes.push_back(fakelegacy::LedWrite{led, on});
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

namespace fakelegacy {

void reset() {
	led_writes.clear();
	pad_flashes.clear();
	indicator_writes.clear();
	control_flushes = 0;
	pad_output_space = 1u << 20;
}

} // namespace fakelegacy
