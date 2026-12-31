/// @file
/// @brief `deluge::app::UiClock`: 44 samples a millisecond, the remainder carried to the next reading, and the count
///        carried on across the counter's wrap.

#include "app/ui_clock.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::app::UiClock;

// clang-format off
describe ui_clock("deluge::app::UiClock", ${
	it("counts a millisecond per 44 samples", _ {
		UiClock clock;
		expect(clock.advance(44)).to_equal(uint32_t{1});
		expect(clock.advance(4400)).to_equal(uint32_t{100});
	});
	it("carries the samples short of a millisecond to the next reading", _ {
		UiClock clock;
		expect(clock.advance(43)).to_equal(uint32_t{0});
		expect(clock.advance(44)).to_equal(uint32_t{1});
		expect(clock.advance(87)).to_equal(uint32_t{1});
		expect(clock.advance(88)).to_equal(uint32_t{2});
	});
	it("keeps counting up across the counter's wrap", _ {
		UiClock clock;
		const uint32_t before = clock.advance(0xFFFFFFF0u);
		const uint32_t after = clock.advance(0x10u + 44);
		// 0x10 samples to the wrap, 0x10 + 44 past it: 76 samples, one millisecond and the remainder before it
		expect(after - before).to_equal((uint32_t{0xFFFFFFF0u} % 44 + 0x20 + 44) / 44);
		expect(after).to_be_greater_than(before);
	});
	it("counts a whole turn of the counter at once", _ {
		UiClock clock;
		expect(clock.advance(0xFFFFFFFFu)).to_equal(uint32_t{0xFFFFFFFFu / 44});
	});
	it("counts the last sample of a millisecond into it", _ {
		UiClock clock;
		expect(clock.advance(44u * 1000u - 1u)).to_equal(uint32_t{999});
		expect(clock.advance(44u * 1000u)).to_equal(uint32_t{1000});
	});
	it("does not move when the counter has not", _ {
		UiClock clock;
		expect(clock.advance(1000)).to_equal(uint32_t{22});
		expect(clock.advance(1000)).to_equal(uint32_t{22});
	});
});
// clang-format on

DELUGE_SPEC(ui_clock_spec, ui_clock)
