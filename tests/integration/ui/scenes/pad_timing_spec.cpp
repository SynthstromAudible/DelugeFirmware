// The pads' live refresh time and dimmer: what each step keeps, and what it sends the control surface.

#include "app/pad_timing.h"
#include "definitions_cxx.hpp"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::app::dimmed_timing;
using deluge::app::DimmedTiming;
using deluge::app::PadTiming;

/// The last values sent, as the control surface would hold them.
struct Sent {
	int32_t refresh_ms = -1;
	int32_t interval = -1;
};
Sent sent;

PadTiming recorded() {
	sent = Sent{};
	return PadTiming{PadTiming::Sink{
	    [](uint8_t ms) { sent.refresh_ms = ms; },
	    [](uint8_t interval) { sent.interval = interval; },
	}};
}

} // namespace

// clang-format off
describe pad_timing_spec_body("the pads' timing", ${
	context("for a dimmer interval", _ {
		it("lowers the refresh time from 23 ms by the interval", _ {
			expect(dimmed_timing(0)).to_equal(DimmedTiming{23, 0});
			expect(dimmed_timing(15)).to_equal(DimmedTiming{8, 15});
		});

		it("holds the refresh time at 8 ms and scales the interval by 1.2 for each step held", _ {
			expect(dimmed_timing(16)).to_equal(DimmedTiming{8, 19});
			expect(dimmed_timing(kMaxLedBrightness)).to_equal(DimmedTiming{8, 148});
		});
	});

	it("starts at the default refresh time with the pads at full brightness", _ {
		const PadTiming timing = recorded();
		expect(timing.refresh_time()).to_equal(PadTiming::kDefaultRefreshTime);
		expect(timing.dimmer_interval()).to_equal(0);
	});

	context("stepping the refresh time", _ {
		it("sends and answers the time it left", _ {
			PadTiming timing = recorded();
			timing.set_refresh_time(254);
			expect(timing.step_refresh_time(1)).to_equal(std::optional<int32_t>{255});
			expect(sent.refresh_ms).to_equal(255);
		});

		it("refuses a step past 255 ms and keeps the time", _ {
			PadTiming timing = recorded();
			timing.set_refresh_time(255);
			expect(timing.step_refresh_time(1)).to_equal(std::optional<int32_t>{});
			expect(timing.refresh_time()).to_equal(255);
		});

		it("refuses a step below 1 ms and keeps the time", _ {
			PadTiming timing = recorded();
			timing.set_refresh_time(2);
			expect(timing.step_refresh_time(-2)).to_equal(std::optional<int32_t>{});
			expect(timing.refresh_time()).to_equal(2);
		});
	});

	context("stepping the dimmer", _ {
		it("brightens on a positive step and answers the brightness in percent", _ {
			PadTiming timing = recorded();
			timing.set_dimmer_interval(1);
			expect(timing.step_dimmer(1)).to_equal(100);
			expect(timing.dimmer_interval()).to_equal(0);
		});

		it("holds a step past full brightness and still answers it", _ {
			PadTiming timing = recorded();
			expect(timing.step_dimmer(1)).to_equal(100);
			expect(timing.dimmer_interval()).to_equal(0);
		});

		it("dims on a negative step, sending the interval and the refresh time it implies", _ {
			PadTiming timing = recorded();
			expect(timing.step_dimmer(-3)).to_equal(88);
			expect(sent.interval).to_equal(3);
			expect(sent.refresh_ms).to_equal(20);
		});

		it("holds a step past the dimmest and still answers it", _ {
			PadTiming timing = recorded();
			timing.set_dimmer_interval(kMaxLedBrightness);
			expect(timing.step_dimmer(-1)).to_equal(0);
			expect(timing.dimmer_interval()).to_equal(kMaxLedBrightness);
		});
	});

	it("takes a brightness level as the dimmer interval below the brightest", _ {
		PadTiming timing = recorded();
		timing.set_brightness_level(10);
		expect(timing.dimmer_interval()).to_equal(kMaxLedBrightness - 10);
		expect(sent.interval).to_equal(kMaxLedBrightness - 10);
	});
});
// clang-format on

DELUGE_SPEC(pad_timing_spec, pad_timing_spec_body)
