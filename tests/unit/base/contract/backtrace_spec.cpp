#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "deluge_base_events.h"
#include "support/spec_main.h"

import deluge.base.contract;

using deluge::contract::capture_backtrace;
using deluge::contract::encode_backtrace;
using deluge::contract::kBacktraceMax;

namespace {

/// Captures from here, so the walk's first frame is a return address inside this function.
[[gnu::noinline]] std::size_t capture_here(std::span<std::uintptr_t> pcs) {
	const std::size_t n = capture_backtrace(pcs);
	// Keeps the call above from being a tail call, so this frame stays on the stack.
	asm volatile("" ::: "memory");
	return n;
}

} // namespace

// clang-format off
describe backtraces("deluge::contract backtraces", ${
	it("encodes the site, the flags, the count and each PC little-endian", _ {
		std::array<std::uint8_t, 256> out{};
		const std::array<std::uint32_t, 2> pcs{0x2001'0004, 0x2002'0010};
		const std::size_t n = encode_backtrace(out, pcs, false);
		expect(n).to_equal(std::size_t{1 + 2 + 8});
		expect(out[0]).to_equal(std::uint8_t{DELUGE_EVENTS_SITE_BACKTRACE});
		expect(out[1]).to_equal(std::uint8_t{0});
		expect(out[2]).to_equal(std::uint8_t{2});
		expect(out[3]).to_equal(std::uint8_t{0x04});
		expect(out[6]).to_equal(std::uint8_t{0x20});
		expect(out[7]).to_equal(std::uint8_t{0x10});
	});

	it("flags a scan", _ {
		std::array<std::uint8_t, 256> out{};
		const std::array<std::uint32_t, 1> pcs{0x2000'0000};
		encode_backtrace(out, pcs, true);
		expect(out[1]).to_equal(std::uint8_t{DELUGE_EVENTS_BACKTRACE_SCANNED});
	});

	it("keeps the innermost kBacktraceMax PCs and flags the rest as truncated", _ {
		std::vector<std::uint32_t> pcs(kBacktraceMax + 5, 0x2000'0000);
		pcs.front() = 0x2000'0040;
		std::array<std::uint8_t, 256> out{};
		const std::size_t n = encode_backtrace(out, pcs, false);
		expect(n).to_equal(1 + 2 + 4 * kBacktraceMax);
		expect(out[1]).to_equal(std::uint8_t{DELUGE_EVENTS_BACKTRACE_TRUNCATED});
		expect(out[2]).to_equal(static_cast<std::uint8_t>(kBacktraceMax));
		expect(out[3]).to_equal(std::uint8_t{0x40});
	});

	it("writes nothing into a buffer too small for the frame", _ {
		std::array<std::uint8_t, 4> out{};
		const std::array<std::uint32_t, 2> pcs{1, 2};
		expect(encode_backtrace(out, pcs, false)).to_equal(std::size_t{0});
	});

	it("unwinds through the capturing function and its callers", _ {
		std::array<std::uintptr_t, kBacktraceMax> pcs{};
		const std::size_t n = capture_here(pcs);
		expect(n).to_be_greater_than(std::size_t{2});
		const auto here = reinterpret_cast<std::uintptr_t>(&capture_here);
		expect(pcs[0] - here).to_be_less_than(std::uintptr_t{256});
	});

	it("stops at the buffer's end", _ {
		std::array<std::uintptr_t, 2> pcs{};
		expect(capture_here(pcs)).to_equal(std::size_t{2});
	});
});
// clang-format on

DELUGE_SPEC(backtrace_spec, backtraces)
