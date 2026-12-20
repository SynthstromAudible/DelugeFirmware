/// @file
/// @brief The device's violation path: write the violation's frame, run the halt hook, halt.

#include "deluge_base_contract.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "libdeluge/trace.h"

import std.compat;

namespace {

/// The installed hook, or null.
std::atomic<DelugeContractHook>& hook_slot() {
	static std::atomic<DelugeContractHook> hook{nullptr};
	return hook;
}

/// Set by the first halt: a violation raised while halting (inside the hook) halts at once, so the first report stays.
std::atomic<bool>& halting() {
	static std::atomic<bool> flag{false};
	return flag;
}

} // namespace

extern "C" void deluge_contract_set_hook(DelugeContractHook hook) noexcept {
	hook_slot().store(hook, std::memory_order_release);
}

extern "C" [[noreturn]] void deluge_contract_halt(const DelugeContractHalt* halt) noexcept {
	if (!halting().exchange(true, std::memory_order_acq_rel)) {
		if (const DelugeContractHook hook = hook_slot().load(std::memory_order_acquire); hook != nullptr) {
			hook(halt);
		}
		else {
			deluge_audio_fade_out();
		}
	}
	deluge_halt();
}

extern "C" [[noreturn]] void deluge_contract_violated(const std::uint8_t* body, std::size_t len, std::uint32_t site,
                                                      std::uint32_t lr, std::uint32_t sp) noexcept {
	// Straight to the ring: no runtime level gates a violation.
	deluge_trace_emit(body, len);
	const DelugeContractHalt halt{
	    .site = site, .lr = lr, .sp = sp, .context = static_cast<std::uint8_t>(deluge_tier_current())};
	deluge_contract_halt(&halt);
}
