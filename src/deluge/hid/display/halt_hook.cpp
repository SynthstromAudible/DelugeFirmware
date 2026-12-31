/// @file
/// @brief The app's halt hook: silence, then the pad report, then the halt screen.

#include "hid/display/halt_hook.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "deluge_base_contract.h"
#include "hid/display/halt_screen.h"
#include "io/debug/fault_pattern.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/build_identity.h"
#include "libdeluge/display.h"
#include "libdeluge/tier.h"
import std;
import deluge.base.contract;
import deluge.ui.gfx.oled.canvas;
import deluge.ui.gfx.oled.metrics;

namespace {

/// The frame the halt screen is drawn into: a halt may come before the shell has a frame of its own.
PLACE_SDRAM_BSS std::array<std::uint8_t, deluge::hid::display::kHaltFrameBytes> halt_frame;

void on_halt(const DelugeContractHalt* halt) {
	// Silence first: the rest can take milliseconds, and the codec would loop the last block meanwhile.
	deluge_audio_fade_out();
	// The pad report, legible with no probe attached.
	deluge_fault_pattern_draw(0, deluge::hid::display::halt_fault_kind(halt->site), halt->lr, halt->sp);
	const std::uint8_t* id = nullptr;
	const std::size_t n = deluge_build_id(&id);
	deluge::hid::display::draw_halt(halt->site, {id, n}, static_cast<DelugeTier>(halt->context), halt_frame);
	deluge_display_draw_now(halt_frame.data());
}

} // namespace

void deluge::hid::display::draw_halt(std::uint32_t site, std::span<const std::uint8_t> build_id, DelugeTier context,
                                     std::span<std::uint8_t, kHaltFrameBytes> frame) {
	namespace oled = deluge::ui::gfx::oled;
	oled::Canvas canvas{frame, oled::kDelugeOled};
	canvas.clear();
	std::int32_t y = oled::kDelugeOled.visible_top;
	for (const auto& line : halt_lines(site, build_id, context)) {
		canvas.draw_string_fixed_advance(line.data(), 0, y, oled::FontId::Apple7, oled::kTextSpacingX);
		y += oled::kTextSpacingY;
	}
}

void deluge::hid::display::install_halt_hook() {
	deluge::contract::set_hook(&on_halt);
}
