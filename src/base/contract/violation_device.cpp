/// @file
/// @brief The device's violation path: write the violation's frame and its backtrace, run the halt hook, halt.

module;
#include "deluge_base_contract.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "libdeluge/trace.h"

module deluge.base.contract;
import std;

namespace {

/// A backtrace frame's body at its largest: the site, the flags, the count and kBacktraceMax PCs.
using BacktraceBody = std::array<std::uint8_t, 3 + (4 * deluge::contract::kBacktraceMax)>;

/// Writes @p pcs as a backtrace frame.
void emit_pcs(std::span<const std::uint32_t> pcs, bool scanned) noexcept {
	BacktraceBody body{};
	const std::size_t n = deluge::contract::encode_backtrace(body, pcs, scanned);
	deluge_trace_emit(body.data(), n);
}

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

// Not inlined, so the first frame the walk returns is always this one's, which it drops.
extern "C" [[gnu::noinline]] void deluge_contract_emit_backtrace() noexcept {
	// One more than a frame carries, so a deeper stack shows as truncated; the first is this function's own.
	std::array<std::uintptr_t, deluge::contract::kBacktraceMax + 2> walked{};
	const std::size_t n = deluge::contract::capture_backtrace(walked);
	std::array<std::uint32_t, deluge::contract::kBacktraceMax + 1> pcs{};
	const std::size_t kept = n == 0 ? 0 : n - 1;
	for (std::size_t i = 0; i < kept; ++i) {
		pcs[i] = static_cast<std::uint32_t>(walked[i + 1]);
	}
	emit_pcs(std::span{pcs}.first(kept), false);
}

extern "C" void deluge_contract_emit_scan(const std::uint32_t* pcs, std::size_t count) noexcept {
	emit_pcs({pcs, count}, true);
}

extern "C" void deluge_contract_halt(const DelugeContractHalt* halt) noexcept {
	// Masked first: the audio render is an interrupt, and left running it would refill the ring the hook fades. A
	// violation raised inside the hook then cannot come from another context either.
	deluge_mask_interrupts();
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

extern "C" void deluge_contract_violated(const std::uint8_t* body, std::size_t len, std::uint32_t site,
                                         std::uint32_t lr, std::uint32_t sp) noexcept {
	// Straight to the ring: no runtime level gates a violation.
	deluge_trace_emit(body, len);
	deluge_contract_emit_backtrace();
	const DelugeContractHalt halt{
	    .site = site, .lr = lr, .sp = sp, .context = static_cast<std::uint8_t>(deluge_tier_current())};
	deluge_contract_halt(&halt);
}
