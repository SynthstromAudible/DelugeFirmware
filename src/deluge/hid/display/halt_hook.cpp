/// @file
/// @brief The app's halt hook: silence, then the pad report, then the halt screen.

#include "hid/display/halt_hook.h"
#include "base/panic.h"
#include "deluge_base_contract.h"
#include "deluge_base_events.h"
#include "hid/display/display.h"
#include "io/debug/fault_pattern.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/build_identity.h"
#include "libdeluge/tier.h"
import std;
import deluge.base.contract;

namespace {

void on_halt(const DelugeContractHalt* halt) {
	// Silence first: the rest can take milliseconds, and the codec would loop the last block meanwhile.
	deluge_audio_fade_out();
	// The pad report, legible with no probe attached: a Rust panic's commit drawn orange, a violation's as a freeze's.
	const DelugeCpuFault kind =
	    halt->site == DELUGE_EVENTS_SITE_PANIC ? DELUGE_CPU_FAULT_RUST_PANIC : DELUGE_CPU_FAULT_FREEZE;
	deluge_fault_pattern_draw(0, kind, halt->lr, halt->sp);
	if (display != nullptr) {
		const std::uint8_t* id = nullptr;
		const std::size_t n = deluge_build_id(&id);
		display->showHalt(halt->site, {id, n}, static_cast<DelugeTier>(halt->context));
	}
}

} // namespace

void deluge::hid::display::install_halt_hook() {
	deluge::contract::set_hook(&on_halt);
}
