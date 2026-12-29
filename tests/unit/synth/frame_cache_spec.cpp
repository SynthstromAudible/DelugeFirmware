/// @file
/// @brief A wavetable's drawing frames: six evenly spaced frames, each resampled to 128 points, handed over with a
///        version that moves on each fill.

#include "instruments/classic/audio/engines/drawing/frame_cache.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>

namespace drawing = deluge::synth::drawing;

namespace {

/// A table of @p frames frames of @p len, frame f holding the constant f (so a cached frame names its source).
std::vector<float> numbered_table(uint32_t frames, uint32_t len) {
	std::vector<float> t(static_cast<std::size_t>(frames) * len);
	for (uint32_t f = 0; f < frames; ++f) {
		for (uint32_t i = 0; i < len; ++i) {
			t[(static_cast<std::size_t>(f) * len) + i] = static_cast<float>(f);
		}
	}
	return t;
}

} // namespace

// clang-format off
describe frame_cache("a wavetable's drawing frames", ${
	it("repeats a one-frame table six times", _ {
		std::vector<float> table(256);
		for (std::size_t i = 0; i < table.size(); ++i) {
			table[i] = static_cast<float>(i) / 256.0F; // a ramp
		}
		drawing::FrameCache cache;
		drawing::cache_frames(table, 1, 256, cache);
		for (const auto& frame : cache.frames) {
			expect(frame[0]).to_equal(0.0F);
			expect(frame[64]).to_be_within(1e-6F).of(0.5F);
			expect(frame[127]).to_be_within(1e-6F).of(254.0F / 256.0F);
		}
	});

	it("takes the first and last frames of a 256-frame table", _ {
		const std::vector<float> table = numbered_table(256, 64);
		drawing::FrameCache cache;
		drawing::cache_frames(table, 256, 64, cache);
		expect(cache.frames[0][10]).to_equal(0.0F);
		expect(cache.frames[1][10]).to_equal(51.0F); // round(255 / 5)
		expect(cache.frames[5][10]).to_equal(255.0F);
	});

	it("reads a loader's int16 frames by their stride, past each frame's guard, scaled", _ {
		// Two frames of 4 at a stride of 5: each frame's fifth sample is a guard the cache never reads
		const std::vector<int16_t> table{16384, 16384, 16384, 16384, -32768, -16384, -16384, -16384, -16384, -32768};
		drawing::FrameCache cache;
		drawing::cache_frames(table, 2, 4, 5, 0x1p-15F, cache);
		for (const float v : cache.frames[0]) {
			expect(v).to_equal(0.5F);
		}
		for (const float v : cache.frames[5]) {
			expect(v).to_equal(-0.5F);
		}
	});

	it("moves the version on each fill", _ {
		const std::vector<float> table = numbered_table(4, 128);
		drawing::FrameCache cache;
		drawing::cache_frames(table, 4, 128, cache);
		drawing::cache_frames(table, 4, 128, cache);
		expect(cache.version).to_equal(2U);
	});

	it("finds a table's cache by the table, and none once it is dropped", _ {
		const int table = 0;
		expect(drawing::frame_cache_for(&table)).to_be_null();
		drawing::FrameCache& cache = drawing::frames_for(&table);
		const std::vector<float> one(128, 0.25F);
		drawing::cache_frames(one, 1, 128, cache);
		const drawing::FrameCache* found = drawing::frame_cache_for(&table);
		expect(found).not_().to_be_null();
		if (found != nullptr) {
			expect(found->frames[3][7]).to_equal(0.25F);
		}
		drawing::drop_frames(&table);
		expect(drawing::frame_cache_for(&table)).to_be_null();
	});
});
// clang-format on

CPPSPEC_SPEC(frame_cache)
