/// @file
/// @brief The app's halt hook: silence, then the pad report, then the halt screen.

#include "io/debug/halt_hook.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "deluge_base_contract.h"
#include "io/debug/fault_pattern.h"
#include "io/debug/halt_screen.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/build_identity.h"
#include "libdeluge/display.h"
#include "libdeluge/tier.h"
import std;
import deluge.base.contract;

namespace {

/// The frame the halt screen is drawn into: a halt may come before the shell has a frame of its own.
PLACE_SDRAM_BSS std::array<std::uint8_t, deluge::debug::kHaltFrameBytes> halt_frame;

void on_halt(const DelugeContractHalt* halt) {
	// Silence first: the rest can take milliseconds, and the codec would loop the last block meanwhile.
	deluge_audio_fade_out();
	// The pad report, legible with no probe attached.
	deluge_fault_pattern_draw(0, deluge::debug::halt_fault_kind(halt->site), halt->lr, halt->sp);
	const std::uint8_t* id = nullptr;
	const std::size_t n = deluge_build_id(&id);
	deluge::debug::draw_halt(halt->site, {id, n}, static_cast<DelugeTier>(halt->context), halt_frame);
	deluge_display_draw_now(halt_frame.data());
}

} // namespace

void deluge::debug::install_halt_hook() {
	deluge::contract::set_hook(&on_halt);
}
