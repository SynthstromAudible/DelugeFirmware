// An arrangement take's quantized length: where its end rounds to at the arranger's zoom, held off the next instance,
// and the later square it may take instead.

#include "model/channel/arrangement_take_length.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"

namespace {

namespace channel = deluge::channel;
using channel::ArrangementTakeLength;

constexpr int32_t kZoom = 96;

} // namespace

// clang-format off
describe arrangement_take_length("an arrangement take's quantized length", ${
	it("rounds the end to the nearest square", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(0, 150, kZoom, std::nullopt);
		expect(length.suggested).to_equal(192);
		expect(length.longer).to_equal(0);
	});

	it("goes a square forward when the rounding lands at or before the take's start", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(100, 120, kZoom, std::nullopt);
		expect(length.suggested).to_equal(92);
		expect(length.longer).to_equal(0);
	});

	it("steps back a square when the next instance overlaps", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(0, 250, kZoom, 200);
		expect(length.suggested).to_equal(192);
		expect(length.longer).to_equal(0);
	});

	it("steps back to the next instance's start when a square back is not after the take's start", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(0, 100, kZoom, 50);
		expect(length.suggested).to_equal(50);
		expect(length.longer).to_equal(0);
	});

	it("offers the later square when it rounded back", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(0, 200, kZoom, std::nullopt);
		expect(length.suggested).to_equal(192);
		expect(length.longer).to_equal(288);
	});

	it("cuts the later square to the next instance", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(0, 200, kZoom, 250);
		expect(length.suggested).to_equal(192);
		expect(length.longer).to_equal(250);
	});

	it("offers no later square when the cut equals the suggested length", _ {
		const ArrangementTakeLength length = channel::arrangement_take_length(0, 200, kZoom, 192);
		expect(length.suggested).to_equal(192);
		expect(length.longer).to_equal(0);
	});
});
// clang-format on

CPPSPEC_SPEC(arrangement_take_length)
