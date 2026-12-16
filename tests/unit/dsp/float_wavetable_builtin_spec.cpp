// The built-in wavetables: their paths, each frame's spectrum, Vowels' formants placed per band, and every built-in
// built into a table the reader reads.

#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/builtin/builtin.h"
#include "dsp/float/wavetable/table.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "dsp/float/wavetable/table_builder.h"
#include "float_wavetable_tables.h"

#include <cppspec.hpp>

namespace {

namespace wt = deluge::dsp::fp::wavetable;
using deluge::dsp::f32;
using Spectrum = std::array<f32, wt::kBuiltinHarmonics>;

[[nodiscard]] Spectrum spectrum_of(wt::Builtin b, uint32_t frame, f32 f0_hz = 0.f) {
	Spectrum s{};
	wt::builtin_spectrum(b, frame, f0_hz, s);
	return s;
}

/// The strongest harmonic from @p from up.
[[nodiscard]] std::size_t strongest(const Spectrum& s, std::size_t from = 1) {
	return static_cast<std::size_t>(std::max_element(s.begin() + static_cast<std::ptrdiff_t>(from), s.end())
	                                - s.begin());
}

[[nodiscard]] f32 db(f32 ratio) {
	return 20.f * std::log10(std::max(ratio, 1e-12f));
}

struct Built {
	std::vector<int16_t> samples;
	wt::View view{};
	wt::BuildError error = wt::BuildError::NONE;
};

[[nodiscard]] Built build(wt::Builtin b, wt::Kind kind, f32 rate_hz) {
	const uint32_t frames = wt::frames_for(kind, wt::builtin_cycles(b));
	const wt::Source source{.cycle_size = 2048, .cycles = wt::builtin_cycles(b)};
	const wt::ScratchSizes sizes = wt::scratch_sizes(source, kind);
	std::vector<f32> spectra_in(sizes.spectra_in);
	std::vector<f32> spectra_out(sizes.spectra_out);
	std::vector<f32> weights(sizes.weights);
	std::vector<f32> block(sizes.block);
	std::vector<f32> cycle(sizes.cycle);
	std::vector<deluge::dsp::fp::fft::Complex> bins(sizes.bins);
	Built t;
	t.samples.assign(wt::table_samples(frames), 0);
	std::vector<int16_t> band_scratch(b == wt::Builtin::Vowels ? t.samples.size() : 0);
	const wt::BuildError e = wt::build_builtin(b, kind, rate_hz, t.samples, t.view.gain, band_scratch,
	                                           {.spectra_in = spectra_in,
	                                            .spectra_out = spectra_out,
	                                            .weights = weights,
	                                            .block = block,
	                                            .cycle = cycle,
	                                            .bins = bins},
	                                           wavetable_tables::transform_for);
	t.error = e;
	t.view.samples = t.samples.data();
	t.view.frames = frames;
	return t;
}

constexpr std::array<wt::Builtin, 4> kAll{wt::Builtin::HarmonicScan, wt::Builtin::Vowels, wt::Builtin::SineSaw,
                                          wt::Builtin::Drawbars};

} // namespace

// clang-format off
describe float_wavetable_builtin("the built-in wavetables", ${
	it("parses built-in paths, with and without a rate", _ {
		const auto vowels = wt::parse_builtin("builtin:vowels@96000");
		expect(vowels.has_value()).to_equal(true);
		expect(static_cast<int>(vowels->which)).to_equal(static_cast<int>(wt::Builtin::Vowels));
		expect(vowels->rate_hz).to_equal(uint32_t{96000});
		const auto saw = wt::parse_builtin("builtin:sine-saw");
		expect(saw.has_value()).to_equal(true);
		expect(static_cast<int>(saw->which)).to_equal(static_cast<int>(wt::Builtin::SineSaw));
		expect(saw->rate_hz).to_equal(uint32_t{0});
		expect(static_cast<int>(wt::parse_builtin("builtin:harmonic-scan@44100")->which)).to_equal(static_cast<int>(wt::Builtin::HarmonicScan));
		expect(static_cast<int>(wt::parse_builtin("builtin:drawbars")->which)).to_equal(static_cast<int>(wt::Builtin::Drawbars));
		for (const char* bad : {"builtin:nope", "builtin:vowels@", "builtin:vowels@x", "builtin:vowels@0",
		                        "builtin:vowels@12x", "builtin:", "WT/a.wav", "", "builtin:sine-sawx"}) {
			expect(wt::parse_builtin(bad).has_value()).to_equal(false);
		}
	});

	it("says only Vowels depends on the rate, and each built-in's frames", _ {
		expect(wt::rate_dependent(wt::Builtin::Vowels)).to_equal(true);
		expect(wt::rate_dependent(wt::Builtin::SineSaw)).to_equal(false);
		expect(wt::rate_dependent(wt::Builtin::HarmonicScan)).to_equal(false);
		expect(wt::rate_dependent(wt::Builtin::Drawbars)).to_equal(false);
		expect(wt::builtin_cycles(wt::Builtin::HarmonicScan)).to_equal(uint32_t{32});
		expect(wt::builtin_cycles(wt::Builtin::Vowels)).to_equal(uint32_t{32});
		expect(wt::builtin_cycles(wt::Builtin::SineSaw)).to_equal(uint32_t{16});
		expect(wt::builtin_cycles(wt::Builtin::Drawbars)).to_equal(uint32_t{16});
	});

	it("starts Sine → Saw as a sine and ends it near a saw", _ {
		const Spectrum first = spectrum_of(wt::Builtin::SineSaw, 0);
		for (std::size_t h = 2; h < first.size(); ++h) {
			expect(db(first[h] / first[1])).to_be_less_than(-80.f);
		}
		const Spectrum last = spectrum_of(wt::Builtin::SineSaw, 15);
		for (std::size_t h = 1; h <= 32; ++h) {
			expect(std::abs(db(last[h] * static_cast<f32>(h) / last[1]))).to_be_less_than(1.f);
		}
	});

	it("moves Harmonic scan's partial up the harmonics", _ {
		std::size_t previous = 0;
		for (uint32_t j = 0; j < 32; ++j) {
			const std::size_t h = strongest(spectrum_of(wt::Builtin::HarmonicScan, j), 2);
			expect(h + 1).to_be_greater_than(previous);
			previous = h;
		}
		expect(strongest(spectrum_of(wt::Builtin::HarmonicScan, 0), 2)).to_be_less_than(std::size_t{3});
		expect(strongest(spectrum_of(wt::Builtin::HarmonicScan, 31), 2)).to_be_greater_than(std::size_t{22});
	});

	it("keeps Drawbars to its drawbar harmonics", _ {
		constexpr std::array<std::size_t, 7> kBars{1, 2, 3, 4, 6, 8, 10};
		for (uint32_t j = 0; j < 16; ++j) {
			const Spectrum s = spectrum_of(wt::Builtin::Drawbars, j);
			const f32 top = *std::max_element(s.begin(), s.end());
			expect(top).to_be_greater_than(0.f);
			for (std::size_t h = 1; h < s.size(); ++h) {
				if (std::ranges::find(kBars, h) == kBars.end()) {
					expect(db(s[h] / top)).to_be_less_than(-80.f);
				}
			}
		}
	});

	it("centres each band's pitch in the band the engines read it for", _ {
		for (std::size_t b = 0; b < deluge::dsp::fp::kSawBands; ++b) {
			const f32 f0 = wt::band_centre_hz(b, 88200.f);
			expect(deluge::dsp::fp::saw_band_for(f0 / 88200.f)).to_equal(b);
		}
	});

	it("places Vowels' first formant at its frequency in every band", _ {
		for (const std::size_t band : {std::size_t{1}, std::size_t{3}, std::size_t{5}}) {
			const f32 f0 = wt::band_centre_hz(band, 88200.f);
			const std::size_t h = strongest(spectrum_of(wt::Builtin::Vowels, 0, f0));
			expect(std::abs((static_cast<f32>(h) * f0) - 730.f)).to_be_less_than(f0 + 1.f);
		}
	});

	it("builds each built-in into a table the reader reads", _ {
		std::vector<std::pair<wt::Builtin, wt::Kind>> cases;
		for (const wt::Builtin b : kAll) {
			cases.emplace_back(b, wt::Kind::PLAIN);
		}
		cases.emplace_back(wt::Builtin::Vowels, wt::Kind::ROTATING);
		for (const auto& [b, kind] : cases) {
			const Built t = build(b, kind, 88200.f);
			expect(static_cast<int>(t.error)).to_equal(static_cast<int>(wt::BuildError::NONE));
			f32 loudest = 0.f;
			for (std::size_t band = 0; band < deluge::dsp::fp::kSawBands; ++band) {
				const int16_t* at = t.view.samples + wt::band_offset(t.view.frames, band);
				for (uint32_t j = 0; j < wt::stored_frames(t.view.frames); ++j) {
					for (std::size_t n = 0; n < deluge::dsp::fp::band_size(band); ++n) {
						const f32 x = static_cast<f32>(at[(j * wt::row_samples(band)) + n]) * 0x1p-15f * t.view.gain[band];
						expect(std::isfinite(x)).to_equal(true);
						expect(std::abs(x)).to_be_less_than(1.001f);
						loudest = std::max(loudest, std::abs(x));
					}
				}
			}
			expect(loudest).to_be_greater_than(0.1f);
		}
	});
});
// clang-format on

CPPSPEC_SPEC(float_wavetable_builtin)
