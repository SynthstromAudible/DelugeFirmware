import deluge.instruments.classic.audio.engines;

#include <cstdint>
#include <limits>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.dsp.core;
import deluge.instruments.classic.types;

using deluge::instruments::classic::audio::engines::RingModEngine;

namespace {
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr int32_t kUnityGain = 1 << 28; ///< The filters' gain at unity, Q28.
} // namespace

// clang-format off
describe ring_mod_level("the ring mod's level", ${
	it("is 2^27 for sines, doubled for a saw and quadrupled for a supersaw or wavetable", _ {
		expect(RingModEngine::level(false, deluge::dsp::Q<28>::from_raw(0), deluge::instruments::classic::types::OscType::Sine, deluge::instruments::classic::types::OscType::Sine).raw()).to_equal(1 << 27);
		expect(RingModEngine::level(false, deluge::dsp::Q<28>::from_raw(0), deluge::instruments::classic::types::OscType::Saw, deluge::instruments::classic::types::OscType::Sine).raw()).to_equal(1 << 28);
		expect(RingModEngine::level(false, deluge::dsp::Q<28>::from_raw(0), deluge::instruments::classic::types::OscType::Sine, deluge::instruments::classic::types::OscType::Supersaw).raw()).to_equal(1 << 29);
	});
	it("takes the filters' gain, rounded to Q27", _ {
		expect(RingModEngine::level(true, deluge::dsp::Q<28>::from_raw(kUnityGain), deluge::instruments::classic::types::OscType::Saw, deluge::instruments::classic::types::OscType::Sine).raw()).to_equal(1 << 28);
	});
	it("holds at full scale rather than wrapping where the shifts pass it", _ {
		// Two supersaws: 2^27 × 16 is 2^31, unfiltered
		expect(RingModEngine::level(false, deluge::dsp::Q<28>::from_raw(0), deluge::instruments::classic::types::OscType::Supersaw, deluge::instruments::classic::types::OscType::Supersaw).raw()).to_equal(kMax);
		// and through a resonant ladder's gain compensation, 1.2 at its top
		expect(RingModEngine::level(true, deluge::dsp::Q<28>::from_raw(322500000), deluge::instruments::classic::types::OscType::Supersaw, deluge::instruments::classic::types::OscType::Wavetable).raw()).to_equal(kMax);
		expect(RingModEngine::level(true, deluge::dsp::Q<28>::from_raw(kUnityGain), deluge::instruments::classic::types::OscType::Supersaw, deluge::instruments::classic::types::OscType::Supersaw).raw()).to_equal(kMax);
	});
});
// clang-format on

DELUGE_SPEC(ring_mod_level_spec, ring_mod_level)
