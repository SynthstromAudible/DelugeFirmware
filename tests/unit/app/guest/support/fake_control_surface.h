#pragma once

#include <cstdint>
#include <vector>

/// @brief Recorders for the board (`libdeluge/control_surface.h`) the shell writes: the host spec suite links no BSP,
///        so `tests/unit/app/guest/support/fake_control_surface.cpp` defines the boundary and records what reaches it.
namespace fake_control_surface {

/// @brief One recorded `deluge_control_set_led` call.
struct LedWrite {
	uint8_t led; ///< The board's LED index (the profile's `led_by_button`).
	bool on;
};

/// @brief One recorded `deluge_control_flash_pad` / `deluge_control_flash_pad_colour` call.
struct PadFlash {
	uint8_t idx;    ///< `y + x * kDisplayHeight`, the pad's index on the board.
	int32_t colour; ///< 0 for `deluge_control_flash_pad`, else the colour index passed.
};

/// @brief One recorded `deluge_control_set_indicator` call.
struct IndicatorWrite {
	uint8_t which;
	uint8_t levels[4];
	uint8_t count;
};

/// @name Recorders
/// @{
extern std::vector<LedWrite> led_writes;
extern std::vector<IndicatorWrite> indicator_writes;
extern int control_flushes;
/// Every pad flash, in order.
extern std::vector<PadFlash> pad_flashes;
/// @}

/// @brief What `deluge_control_pad_output_space()` reports. Large by default: no back-pressure.
extern uint32_t pad_output_space;

/// @brief Clear every recorder.
void reset();

} // namespace fake_control_surface
