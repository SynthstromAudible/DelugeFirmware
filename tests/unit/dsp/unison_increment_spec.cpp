import deluge.instruments.classic.audio.controls;

#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.pitch;

using deluge::dsp::UQ;
using deluge::instruments::classic::audio::controls::detuned_increment;
using deluge::instruments::classic::audio::controls::wave_phase_increment;

namespace {
/// The top unison part's detuner at the widest detune: +25 cents.
deluge::dsp::fixed::FineTune widest() {
	return deluge::dsp::fixed::FineTune::of_step(1073741800);
}
} // namespace

// clang-format off
describe unison_increment("a unison part's increment", ${
	it("is the base detuned, below 2^31", _ {
		const deluge::dsp::fixed::FineTune none;
		expect(detuned_increment(UQ<32>::from_raw(1 << 28), none).value_or(UQ<32>{}).raw()).to_equal(uint32_t{1} << 28);
		expect(detuned_increment(UQ<32>::from_raw(1 << 30), widest()).value_or(UQ<32>{}).raw())
		    .to_be_greater_than(uint32_t{1} << 30);
	});
	it("is none where the detune takes it to 2^31 or above, in either format", _ {
		// A 44056 Hz sample transposed up near its limit, at osc +49 and master +49 cents: the widest detune's top part
		// lands at 2174034120, past 2^31.
		expect(detuned_increment(UQ<24>::from_raw(2142841048U), widest()).has_value()).to_be_false();
		expect(detuned_increment(UQ<32>::from_raw(2142841048U), widest()).has_value()).to_be_false();
		expect(detuned_increment(UQ<24>::from_raw(2000000000U), widest()).has_value()).to_be_true();
	});
});

describe wave_increment("a wave's phase increment", ${
	it("halves an octave down, however far below the lowest note", _ {
		for (int32_t code = -170; code <= 100; code++) {
			expect(wave_phase_increment(code - 12).value_or(UQ<32>{}).raw())
			    .to_equal(wave_phase_increment(code).value_or(UQ<32>{}).raw() / 2);
		}
	});
});
// clang-format on

DELUGE_SPEC(unison_increment_spec, unison_increment, wave_increment)
