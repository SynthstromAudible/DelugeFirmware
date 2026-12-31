#include "instruments/classic/audio/sources/sample/time_stretch_adjust.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.fixed.tables;
import deluge.dsp.fixed.timestretch;
import deluge.dsp.fixed.osc;
import deluge.base.numeric.small_tables;

using namespace deluge::dsp::fixed;

namespace {
/// FNV-1a over a table's values, as little-endian 32-bit words: a record of every entry.
template <typename Array>
constexpr uint32_t fingerprint(const Array& table) {
	uint32_t h = 2166136261u;
	for (auto v : table) {
		const auto w = static_cast<uint32_t>(static_cast<int32_t>(v));
		for (int b = 0; b < 32; b += 8) {
			h = (h ^ ((w >> b) & 0xFFu)) * 16777619u;
		}
	}
	return h;
}

// Recorded from the app's tables these replace (sineWaveSmall, decayTableSmall4/8, timeStretchAdjustTable).
constexpr uint32_t kSineSmallFingerprint = 0x5b634410;
constexpr uint32_t kDecaySmall4Fingerprint = 0x67b60de0;
constexpr uint32_t kDecaySmall8Fingerprint = 0xfe5011a2;
constexpr uint32_t kTimeStretchAdjustFingerprint = 0x35988bd8;
// The manual time-stretch factors the sample source reads: amounts -48 to +48.
constexpr uint32_t kManualStretchFingerprint = 0x0beafbd8;
} // namespace

static_assert(tables::kSineSmall[0] == 0 && tables::kSineSmall[64] == 32767); // a quarter turn is +1.0
static_assert(tables::kDecaySmall8[0] == 65535);                              // the decay starts at 1.0
static_assert(fingerprint(tables::kSineSmall) == kSineSmallFingerprint);

// clang-format off
describe dsp_tables("the DSP library's lookup tables", ${
	it("hold the values the synth was recorded with", _ {
		expect(fingerprint(tables::kSineSmall)).to_equal(kSineSmallFingerprint);
		expect(fingerprint(tables::kDecaySmall4)).to_equal(kDecaySmall4Fingerprint);
		expect(fingerprint(tables::kDecaySmall8)).to_equal(kDecaySmall8Fingerprint);
		expect(fingerprint(deluge::synth::kTimeStretchAdjust)).to_equal(kTimeStretchAdjustFingerprint);
	});

	it("hold the manual time-stretch factors the sample source was recorded with", _ {
		const std::span<const int32_t> table{deluge::synth::kTimeStretchAdjust};
		expect(fingerprint(table.first<97>())).to_equal(kManualStretchFingerprint);
		expect(std::ranges::all_of(table.subspan<97>(), [](int32_t factor) { return factor == 0; })).to_be_true();
		std::array<int32_t, 97> factors{};
		std::ranges::transform(deluge::dsp::fixed::timestretch::kManualStretch, factors.begin(),
		                       [](deluge::dsp::fixed::timestretch::Ratio factor) { return static_cast<int32_t>(factor.raw()); });
		expect(fingerprint(factors)).to_equal(kManualStretchFingerprint);
	});

	it("read sine through base's reader exactly as through kSineTable", _ {
		int32_t mismatches = 0;
		for (const uint8_t bits : {uint8_t{10}, uint8_t{17}, uint8_t{32}}) {
			const uint64_t turn = uint64_t{1} << bits;
			for (uint64_t phase = 0; phase < turn; phase += (turn >> 12) | 1) {
				const auto p = static_cast<uint32_t>(phase);
				mismatches += deluge::base::numeric::sine_at(p, bits) != kSineTable.value(p, bits) ? 1 : 0;
			}
		}
		expect(mismatches).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(dsp_tables_spec, dsp_tables)
