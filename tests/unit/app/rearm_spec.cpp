/// @file
/// @brief `deluge::app::rearm_in_ms`: the ui pass's absolute deadline turned into the delay a scheduler arms.

#include "app/rearm.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::app::kUiMaxRearmMs;
using deluge::app::kUiMinRearmMs;
using deluge::app::rearm_in_ms;

// clang-format off
describe app_rearm("deluge::app::rearm_in_ms", $ {
	it("asks the floor for a deadline already past", _ {
		expect(rearm_in_ms(100u, 200u, false)).to_equal(std::optional<uint32_t>{kUiMinRearmMs});
	});
	it("asks the floor for a deadline of now", _ {
		expect(rearm_in_ms(200u, 200u, false)).to_equal(std::optional<uint32_t>{kUiMinRearmMs});
	});
	it("asks the time left for a deadline ahead", _ {
		expect(rearm_in_ms(250u, 200u, false)).to_equal(std::optional<uint32_t>{50u});
	});
	it("measures across the clock's wrap by the difference", _ {
		expect(rearm_in_ms(5u, 0xFFFFFFF0u, false)).to_equal(std::optional<uint32_t>{21u});
	});
	it("clamps a far deadline to the ceiling", _ {
		expect(rearm_in_ms(200u + 10'000'000u, 200u, false)).to_equal(std::optional<uint32_t>{kUiMaxRearmMs});
	});
	it("polls at the floor while the SD lock holds input back and nothing else is due", _ {
		expect(rearm_in_ms(std::nullopt, 200u, true)).to_equal(std::optional<uint32_t>{kUiMinRearmMs});
	});
	it("asks nothing with nothing due and no lock: input wakes the pass", _ {
		expect(rearm_in_ms(std::nullopt, 200u, false)).to_equal(std::optional<uint32_t>{});
	});
});
// clang-format on

DELUGE_SPEC(rearm_spec, app_rearm)
