#include "base/panic.h"
#include "io/debug/fault_pattern.h"
#include "libdeluge/build_identity.h"
#include "libdeluge/fault.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

#if defined(__linux__)
#include <sys/mman.h>
#endif

#include "cppspec.hpp"

// The board side of libdeluge/fault.h, recording what the renderer sends to the pad driver. Code is
// [kCodeStart, kCodeEnd) and [kAltCodeStart, kAltCodeEnd); the stack is whichever array a spec walks.
namespace {

constexpr uint32_t kCodeStart = 0x1000;
constexpr uint32_t kCodeEnd = 0x8000;
// A second code range, as a board running some of its code from external RAM declares.
constexpr uint32_t kAltCodeStart = 0x10000;
constexpr uint32_t kAltCodeEnd = 0x18000;

std::vector<uint8_t> sent;
int flushes = 0;
std::span<uint32_t> stack;
uintptr_t dataAddress = 0;

/// One column pair as the PIC receives it: a select byte, then 16 pads of RGB.
struct ColumnPair {
	uint8_t select = 0;
	std::array<std::array<uint8_t, 3>, 16> pads{};
};

/// A drawn value: the bits of the lit pads, in their colour (black when nothing is lit).
struct Drawn {
	uint32_t value = 0;
	std::string colour = "black";
};

std::string colourName(std::array<uint8_t, 3> rgb) {
	if (rgb == std::array<uint8_t, 3>{0, 0, 0}) {
		return "black";
	}
	if (rgb == std::array<uint8_t, 3>{255, 0, 255}) {
		return "magenta";
	}
	if (rgb == std::array<uint8_t, 3>{0, 0, 255}) {
		return "blue";
	}
	if (rgb == std::array<uint8_t, 3>{0, 255, 0}) {
		return "green";
	}
	if (rgb == std::array<uint8_t, 3>{0, 255, 255}) {
		return "cyan";
	}
	if (rgb == std::array<uint8_t, 3>{255, 0, 0}) {
		return "red";
	}
	if (rgb == std::array<uint8_t, 3>{255, 255, 0}) {
		return "yellow";
	}
	if (rgb == std::array<uint8_t, 3>{255, 255, 255}) {
		return "white";
	}
	if (rgb == std::array<uint8_t, 3>{255, 128, 0}) {
		return "orange";
	}
	return "other";
}

std::vector<ColumnPair> columnPairs() {
	std::vector<ColumnPair> pairs;
	size_t at = 0;
	while (at + 1 + 16 * 3 <= sent.size()) {
		ColumnPair pair;
		pair.select = sent[at++];
		for (auto& pad : pair.pads) {
			pad = {sent[at], sent[at + 1], sent[at + 2]};
			at += 3;
		}
		pairs.push_back(pair);
	}
	return pairs;
}

/// Reads the given pairs' pads, most significant bit first, as one number.
Drawn read(std::span<ColumnPair const> pairs) {
	Drawn drawn;
	for (ColumnPair const& pair : pairs) {
		for (auto const& pad : pair.pads) {
			drawn.value <<= 1;
			if (pad != std::array<uint8_t, 3>{0, 0, 0}) {
				drawn.value |= 1;
				drawn.colour = colourName(pad);
			}
		}
	}
	return drawn;
}

/// The 32-bit pointer in main-grid slot `slot` (two column pairs each).
Drawn pointerAt(std::vector<ColumnPair> const& pairs, size_t slot) {
	return read(std::span{pairs}.subspan(slot * 2, 2));
}

/// The commit ID's first two bytes on the sidebar, the ninth column pair.
Drawn commit(std::vector<ColumnPair> const& pairs) {
	return read(std::span{pairs}.subspan(8, 1));
}

/// Stack words at addresses the pattern can hold: it walks the stack through 32-bit addresses, as the device's are.
/// Where pointers are wider (a 64-bit Linux host), the words live in a page mapped below 4 GiB.
std::span<uint32_t> deviceStack(std::initializer_list<uint32_t> words) {
	constexpr size_t kCapacity = 64;
#if defined(__linux__) && defined(MAP_32BIT)
	static auto* const words_at = [] {
		void* page = mmap(nullptr, kCapacity * sizeof(uint32_t), PROT_READ | PROT_WRITE,
		                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
		return page == MAP_FAILED ? nullptr : static_cast<uint32_t*>(page);
	}();
#else
	static std::array<uint32_t, kCapacity> storage{};
	static auto* const words_at = storage.data();
#endif
	if (words_at == nullptr || words.size() > kCapacity) {
		return {};
	}
	std::ranges::copy(words, words_at);
	return {words_at, words.size()};
}

uint32_t address(uint32_t& word) {
	return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&word));
}

/// The identity deluge_build_identity() reports; a spec may set its commit.
DelugeBuildIdentity identity{"a1b2", false};

void reset() {
	identity = DelugeBuildIdentity{"a1b2", false};
	sent.clear();
	flushes = 0;
	stack = {};
	dataAddress = 0;
}

} // namespace

extern "C" {
const DelugeBuildIdentity* deluge_build_identity(void) noexcept {
	return &identity;
}

void deluge_fault_ranges(DelugeFaultRanges* out) noexcept {
	*out = DelugeFaultRanges{};
	out->code_start = kCodeStart;
	out->code_end = kCodeEnd;
	out->alt_code_start = kAltCodeStart;
	out->alt_code_end = kAltCodeEnd;
	if (!stack.empty()) {
		out->stack_start = reinterpret_cast<uintptr_t>(stack.data());
		out->stack_end = reinterpret_cast<uintptr_t>(stack.data() + stack.size());
	}
}

uintptr_t deluge_fault_data_address() noexcept {
	return dataAddress;
}

void deluge_fault_pad_write(uint8_t byte) noexcept {
	sent.push_back(byte);
}

// The fault report fades the codec first; the recording board has none.
void deluge_audio_fade_out() noexcept {
}
void deluge_fault_pad_flush() noexcept {
	flushes++;
}
}

// clang-format off
describe fault_pattern("deluge_fault_pattern_draw", $ {
	before_each([] { reset(); });

	it("draws the faulting instruction, the caller and the stack's return addresses, then the commit", _{
		stack = deviceStack({0x3001, 0, 0, 0x4001, 0, 0, 0, 0});
		deluge_fault_pattern_draw(0x1234, DELUGE_CPU_FAULT_UNDEFINED, 0x2001, address(stack[0]));

		auto pairs = columnPairs();
		expect(pairs.size()).to_equal(size_t{9});
		for (size_t i = 0; i < pairs.size(); i++) {
			expect(static_cast<int>(pairs[i].select)).to_equal(static_cast<int>(i + 1));
		}
		expect(pointerAt(pairs, 0).value).to_equal(uint32_t{0x1234});
		expect(pointerAt(pairs, 0).colour).to_equal(std::string{"magenta"});
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0x1fff});
		expect(pointerAt(pairs, 1).colour).to_equal(std::string{"blue"});
		expect(pointerAt(pairs, 2).value).to_equal(uint32_t{0x2fff});
		expect(pointerAt(pairs, 2).colour).to_equal(std::string{"green"});
		expect(pointerAt(pairs, 3).value).to_equal(uint32_t{0x3fff});
		expect(pointerAt(pairs, 3).colour).to_equal(std::string{"cyan"});
		expect(commit(pairs).value).to_equal(uint32_t{0xa1b2});
		expect(flushes).to_equal(1);
	});

	it("draws a commit that is not hex, as a build outside a git work tree reports it, as zeros", _{
		identity.commit = "unknown";
		deluge_fault_pattern_draw(0x1234, DELUGE_CPU_FAULT_UNDEFINED, 0x2001, 0);
		expect(commit(columnPairs()).value).to_equal(uint32_t{0x0000});
	});

	it("draws a data abort's data address in white, after the faulting instruction", _{
		stack = deviceStack({0x3001, 0, 0, 0x4001, 0, 0, 0, 0});
		dataAddress = 0x20001000;
		deluge_fault_pattern_draw(0x1234, DELUGE_CPU_FAULT_DATA_ABORT, 0x2001, address(stack[0]));

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 0).value).to_equal(uint32_t{0x1234});
		expect(pointerAt(pairs, 0).colour).to_equal(std::string{"magenta"});
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0x20001000});
		expect(pointerAt(pairs, 1).colour).to_equal(std::string{"white"});
		expect(pointerAt(pairs, 2).value).to_equal(uint32_t{0x1fff});
		expect(pointerAt(pairs, 2).colour).to_equal(std::string{"blue"});
		expect(pointerAt(pairs, 3).value).to_equal(uint32_t{0x2fff});
		expect(commit(pairs).colour).to_equal(std::string{"red"});
	});

	it("keeps a null data address's slot, unlit", _{
		dataAddress = 0;
		deluge_fault_pattern_draw(0x1234, DELUGE_CPU_FAULT_DATA_ABORT, 0x2001, 0);

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0});
		expect(pointerAt(pairs, 2).value).to_equal(uint32_t{0x1fff});
		expect(pointerAt(pairs, 2).colour).to_equal(std::string{"blue"});
	});

	it("draws no data address for other faults", _{
		dataAddress = 0x20001000;
		deluge_fault_pattern_draw(0x1234, DELUGE_CPU_FAULT_PREFETCH_ABORT, 0x2001, 0);

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0x1fff});
		expect(pointerAt(pairs, 1).colour).to_equal(std::string{"blue"});
	});

	it("leaves out a faulting instruction that isn't code, as a call through a null pointer gives", _{
		deluge_fault_pattern_draw(0x4, DELUGE_CPU_FAULT_PREFETCH_ABORT, 0x2001, 0);

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 0).value).to_equal(uint32_t{0x1fff});
		expect(pointerAt(pairs, 0).colour).to_equal(std::string{"blue"});
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0});
	});

	it("draws a contract halt from its caller, with no faulting instruction", _{
		deluge_fault_pattern_draw(0, DELUGE_CPU_FAULT_CONTRACT, 0x2001, 0);

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 0).value).to_equal(uint32_t{0x1fff});
		expect(pointerAt(pairs, 0).colour).to_equal(std::string{"blue"});
		expect(commit(pairs).colour).to_equal(std::string{"yellow"});
	});

	it("colours the commit by fault type", _{
		struct Case {
			DelugeCpuFault type;
			std::string colour;
		};
		for (Case const& c : {Case{DELUGE_CPU_FAULT_UNDEFINED, "green"}, Case{DELUGE_CPU_FAULT_PREFETCH_ABORT, "blue"},
		                      Case{DELUGE_CPU_FAULT_DATA_ABORT, "red"}, Case{DELUGE_CPU_FAULT_RESERVED, "magenta"},
		                      Case{DELUGE_CPU_FAULT_RUST_PANIC, "orange"},
		                      Case{DELUGE_CPU_FAULT_CONTRACT, "yellow"}, Case{DELUGE_CPU_FAULT_SVC, "cyan"}}) {
			reset();
			deluge_fault_pattern_draw(0, c.type, 0, 0);
			expect(commit(columnPairs()).colour).to_equal(c.colour);
		}
	});

	it("skips a stack word that repeats the last return address found", _{
		stack = deviceStack({0x3001, 0, 0, 0x4001, 0, 0, 0x4001, 0x5001, 0, 0, 0, 0});
		deluge_fault_pattern_draw(0, DELUGE_CPU_FAULT_UNDEFINED, 0, address(stack[0]));

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 0).value).to_equal(uint32_t{0x2fff});
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0x3fff});
		expect(pointerAt(pairs, 2).value).to_equal(uint32_t{0x4fff});
		expect(pointerAt(pairs, 3).value).to_equal(uint32_t{0});
	});

	it("draws return addresses in the second code range, and none past either range", _{
		stack = deviceStack({0x8001, 0x18001, 0x10101, 0, 0, 0x17ff1, 0, 0});
		deluge_fault_pattern_draw(0x10201, DELUGE_CPU_FAULT_UNDEFINED, 0, address(stack[0]));

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 0).value).to_equal(uint32_t{0x10201});
		expect(pointerAt(pairs, 1).value).to_equal(uint32_t{0x100ff});
		expect(pointerAt(pairs, 2).value).to_equal(uint32_t{0x17fef});
		expect(pointerAt(pairs, 3).value).to_equal(uint32_t{0});
	});

	it("skips stack words that are the caller or the faulting instruction, already drawn", _{
		stack = deviceStack({0x2001, 0x1234, 0x3001, 0, 0, 0, 0, 0});
		deluge_fault_pattern_draw(0x1234, DELUGE_CPU_FAULT_UNDEFINED, 0x2001, address(stack[0]));

		auto pairs = columnPairs();
		expect(pointerAt(pairs, 2).value).to_equal(uint32_t{0x2fff});
		expect(pointerAt(pairs, 3).value).to_equal(uint32_t{0});
	});

	it("lists, for the stream, the faulting instruction, the interrupted code's return address, then the stack's", _{
		stack = deviceStack({0x3001, 0, 0, 0x4001, 0, 0, 0, 0});
		std::array<uint32_t, 8> pcs{};
		const uint32_t count = deluge_fault_collect_pcs(0x1234, 0x2001, address(stack[0]), pcs.data(), pcs.size());
		expect(std::vector(pcs.begin(), pcs.begin() + count))
		    .to_equal(std::vector<uint32_t>{0x1234, 0x2001, 0x3001, 0x4001});
	});

	it("keeps the stream's first slot for the faulting instruction even when it is not code", _{
		std::array<uint32_t, 8> pcs{};
		const uint32_t count = deluge_fault_collect_pcs(0x4, 0x2001, 0, pcs.data(), pcs.size());
		expect(std::vector(pcs.begin(), pcs.begin() + count)).to_equal(std::vector<uint32_t>{0x4, 0x2001});
	});

	it("stops the stream's chain at the room it is given", _{
		stack = deviceStack({0x3001, 0, 0, 0x4001, 0, 0, 0x5001, 0});
		std::array<uint32_t, 3> pcs{};
		expect(deluge_fault_collect_pcs(0x1234, 0x2001, address(stack[0]), pcs.data(), pcs.size()))
		    .to_equal(uint32_t{3});
		expect(pcs[2]).to_equal(uint32_t{0x3001});
	});
});

CPPSPEC_SPEC(fault_pattern)
