/// @file
/// @brief Backtraces: the unwinder walk and the frame encoding the device and host builds share.

module;
#include "deluge_base_events.h"
#include <unwind.h>

module deluge.base.contract;
import std;

namespace deluge::contract {
namespace {

/// The walk's state: where the PCs go, how many it holds, and whether capture_backtrace's own frame is behind it.
struct Walk {
	std::span<std::uintptr_t> pcs;
	std::size_t count = 0;
	bool past_self = false;
};

_Unwind_Reason_Code step(_Unwind_Context* context, void* arg) {
	auto& walk = *static_cast<Walk*>(arg);
	if (!walk.past_self) {
		walk.past_self = true;
		return _URC_NO_REASON;
	}
	if (walk.count == walk.pcs.size()) {
		return _URC_END_OF_STACK;
	}
	walk.pcs[walk.count++] = _Unwind_GetIP(context);
	return _URC_NO_REASON;
}

} // namespace

std::size_t encode_backtrace(std::span<std::uint8_t> out, std::span<const std::uint32_t> pcs, bool scanned) noexcept {
	const std::size_t count = std::min(pcs.size(), kBacktraceMax);
	const std::size_t size = 3 + (4 * count);
	if (out.size() < size) {
		return 0;
	}
	unsigned flags = scanned ? DELUGE_EVENTS_BACKTRACE_SCANNED : 0U;
	if (pcs.size() > kBacktraceMax) {
		flags |= DELUGE_EVENTS_BACKTRACE_TRUNCATED;
	}
	out[0] = DELUGE_EVENTS_SITE_BACKTRACE;
	out[1] = static_cast<std::uint8_t>(flags);
	out[2] = static_cast<std::uint8_t>(count);
	std::size_t at = 3;
	for (const std::uint32_t pc : pcs.first(count)) {
		for (unsigned shift = 0; shift < 32; shift += 8) {
			out[at++] = static_cast<std::uint8_t>(pc >> shift);
		}
	}
	return size;
}

[[gnu::noinline]] std::size_t capture_backtrace(std::span<std::uintptr_t> pcs) noexcept {
	Walk walk{.pcs = pcs};
	_Unwind_Backtrace(&step, &walk);
	return walk.count;
}

} // namespace deluge::contract
