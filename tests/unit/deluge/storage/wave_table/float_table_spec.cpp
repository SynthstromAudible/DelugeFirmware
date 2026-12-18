// tests/unit/deluge/storage/wave_table/float_table_spec.cpp
#include "definitions_cxx.hpp"
#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "storage/audio/audio_file_format.h"
#include "storage/wave_table/float_table.h"

#include "dsp/fixed/wavetable/band_builder.h" // kCycleHeadroomBits
#include "dsp/float/wavetable/build_transforms.h"
#include "dsp/float/wavetable/table_builder.h"

#include "storage/wave_table/float_table_cache.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "cppspec.hpp"

namespace wt = deluge::dsp::fp::wavetable;
namespace ff = deluge::dsp::fp::fft;
using deluge::dsp::f32;
using deluge::storage::CycleSource;
using deluge::storage::FloatTable;
using deluge::storage::TableMemory;

namespace {

/// A counting allocator that fails the allocation of exactly fail_bytes, once.
struct Counting {
	static inline std::size_t live = 0;
	static inline std::size_t fail_bytes = 0;
	static inline std::size_t fail_nth = 0; ///< fail the nth allocation from now (1-based; 0: none)
	static void* alloc(std::size_t bytes, std::size_t align) {
		if (bytes == fail_bytes) {
			fail_bytes = 0;
			return nullptr;
		}
		if (fail_nth != 0 && --fail_nth == 0) {
			return nullptr;
		}
		++live;
		return std::aligned_alloc(align, (bytes + align - 1) / align * align);
	}
	static void release(void* p) {
		if (p != nullptr) {
			--live;
			std::free(p);
		}
	}
};
constexpr TableMemory kMemory{.alloc = Counting::alloc, .release = Counting::release};

/// Seeded Q31 >> kCycleHeadroomBits cycles, as WaveTableCycleReader yields them; fails read @p fail_at (0: never).
class FakeCycles final : public CycleSource {
public:
	FakeCycles(int32_t size, uint32_t fail_at = 0) : size_{size}, fail_at_{fail_at} {}
	Error open() override { return Error::NONE; }
	Error read_cycle(std::span<int32_t> cycle) override {
		++reads_;
		if (reads_ == fail_at_) {
			return Error::FILE_UNREADABLE;
		}
		for (std::size_t n = 0; n < cycle.size(); ++n) {
			cycle[n] = value(reads_ - 1, n);
		}
		return Error::NONE;
	}
	[[nodiscard]] static int32_t value(uint32_t j, std::size_t n) {
		uint32_t h = (j * 0x85EBCA77U) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
		h ^= h >> 16;
		h *= 0x85EBCA6BU;
		return static_cast<int32_t>(h) >> deluge::dsp::fixed::kCycleHeadroomBits;
	}

private:
	int32_t size_;
	uint32_t fail_at_;
	uint32_t reads_ = 0;
};

/// A direct TableBuilder build of FakeCycles' series: the samples and gains.
struct Direct {
	std::vector<int16_t> samples;
	std::array<f32, deluge::dsp::fp::kSawBands> gains{};
};
Direct direct(wt::Source source, wt::Kind kind) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const wt::ScratchSizes sizes = wt::scratch_sizes(source, kind);
	std::vector<f32> a(sizes.spectra_in), b(sizes.spectra_out), c(sizes.weights), d(sizes.block), e(sizes.cycle);
	std::vector<ff::Complex> bins(sizes.bins);
	std::vector<std::byte> storage(wt::BuildTransforms::storage_bytes(source, kind));
	wt::BuildTransforms arena{storage};
	const wt::BuildTransforms::Scope scope{arena};
	wt::TableBuilder builder{source,
	                         kind,
	                         {.spectra_in = a, .spectra_out = b, .weights = c, .block = d, .cycle = e, .bins = bins},
	                         wt::BuildTransforms::Scope::function()};
	for (uint32_t j = 0; j < source.cycles; ++j) {
		const std::span<f32> in = builder.cycle_input();
		for (std::size_t n = 0; n < in.size(); ++n) {
			in[n] = static_cast<f32>(FakeCycles::value(j, n)) * 0x1p-19f; // 2^-(31 - kCycleHeadroomBits)
		}
		std::ignore = builder.add_cycle();
	}
	Direct out;
	out.samples.assign(wt::table_samples(wt::frames_for(kind, source.cycles)), 0);
	std::ignore = builder.finish(out.samples, out.gains);
	return out;
}

} // namespace

// clang-format off
describe float_table("float table", $ {
	before_each([] { Counting::live = 0; Counting::fail_bytes = 0; Counting::fail_nth = 0; });
	it("builds either kind as the builder does", _ {
		const wt::Source source{.cycle_size = 2048, .cycles = 8};
		for (const wt::Kind kind : {wt::Kind::PLAIN, wt::Kind::ROTATING}) {
			FloatTable t{kind, kMemory};
			FakeCycles cycles{2048};
			expect(t.build(cycles, source)).to_equal(Error::NONE);
			const Direct want = direct(source, kind);
			expect(t.view().frames).to_equal(wt::frames_for(kind, 8));
			expect(std::vector<int16_t>(t.samples().begin(), t.samples().end())).to_equal(want.samples);
			for (std::size_t b = 0; b < want.gains.size(); ++b) { expect(t.view().gain[b]).to_equal(want.gains[b]); }
			expect(t.note()).to_equal(FloatTable::LoadNote::BUILT);
		}
		expect(Counting::live).to_equal(std::size_t{0}); // each table freed with its FloatTable
	});
	it("refuses a source the builder refuses, keeping no table", _ {
		FloatTable t{wt::Kind::PLAIN, kMemory};
		FakeCycles cycles{4};
		expect(t.build(cycles, {.cycle_size = 4, .cycles = 1})).to_equal(Error::FILE_NOT_LOADABLE_AS_WAVETABLE);
		expect(t.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
		expect(Counting::live).to_equal(std::size_t{0});
	});
	it("counts a source's cycles as the q31 wavetable does, refusing what the builder refuses", _ {
		using deluge::storage::wavetable_source;
		const auto source = [](int32_t cycle, uint32_t length) {
			const auto s = wavetable_source(cycle, length);
			return s ? std::pair{s->cycle_size, s->cycles} : std::pair{-1, 0U};
		};
		expect(source(2048, 2048 * 256)).to_equal(std::pair{2048, 256U});
		expect(source(2048, (2048 * 3) + 100)).to_equal(std::pair{2048, 3U}); // whole cycles of a power of two
		expect(source(600, 600)).to_equal(std::pair{600, 1U});
		expect(source(600, 1000)).to_equal(std::pair{600, 1U});               // one cycle of another size
		expect(source(4096, 2048)).to_equal(std::pair{2048, 1U});             // the cycle clamped to the file
		for (const auto& [cycle, length] : {std::pair{600, 1200U}, std::pair{4, 4U}, std::pair{2048, 2048U * 2000U},
		                                    std::pair{2048, 0U}}) {
			expect(wavetable_source(cycle, length).error()).to_equal(Error::FILE_NOT_LOADABLE_AS_WAVETABLE);
		}
	});
	it("refuses when the table cannot be allocated, keeping no table and leaking nothing", _ {
		const wt::Source source{.cycle_size = 2048, .cycles = 8};
		FloatTable t{wt::Kind::ROTATING, kMemory};
		FakeCycles cycles{2048};
		Counting::fail_bytes = 2 * wt::table_samples(wt::frames_for(wt::Kind::ROTATING, 8));
		expect(t.build(cycles, source)).to_equal(Error::INSUFFICIENT_RAM);
		expect(t.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
		expect(Counting::live).to_equal(std::size_t{0});
	});
	it("refuses when the build's scratch cannot be allocated, keeping no table and leaking nothing", _ {
		FloatTable t{wt::Kind::ROTATING, kMemory};
		FakeCycles cycles{2048};
		Counting::fail_nth = 2; // the table first, then the scratch
		expect(t.build(cycles, {.cycle_size = 2048, .cycles = 8})).to_equal(Error::INSUFFICIENT_RAM);
		expect(t.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
		expect(Counting::live).to_equal(std::size_t{0});
	});
	it("refuses a build started while another holds the transforms, keeping no table", _ {
		std::vector<std::byte> storage(64);
		wt::BuildTransforms other{storage};
		const wt::BuildTransforms::Scope busy{other};
		FloatTable t{wt::Kind::PLAIN, kMemory};
		FakeCycles cycles{2048};
		expect(t.build(cycles, {.cycle_size = 2048, .cycles = 2})).to_equal(Error::BUG);
		expect(t.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
		expect(Counting::live).to_equal(std::size_t{0});
	});
	it("passes a read error through, keeping no table", _ {
		FloatTable t{wt::Kind::PLAIN, kMemory};
		FakeCycles cycles{2048, 3};
		expect(t.build(cycles, {.cycle_size = 2048, .cycles = 8})).to_equal(Error::FILE_UNREADABLE);
		expect(t.view().samples).to_equal(static_cast<const int16_t*>(nullptr));
		expect(Counting::live).to_equal(std::size_t{0});
	});
	it("adopts a cached table as it was built", _ {
		const wt::Source source{.cycle_size = 2048, .cycles = 8};
		FloatTable built{wt::Kind::ROTATING, kMemory};
		FakeCycles cycles{2048};
		expect(built.build(cycles, source)).to_equal(Error::NONE);
		const deluge::storage::CacheKey key{.source_hash = 1, .source_bytes = 2, .cycle_size = 2048, .source_cycles = 8,
		                                    .byte_depth = 2, .format = RawDataFormat::NATIVE, .kind = wt::Kind::ROTATING};
		FloatTable cached{wt::Kind::ROTATING, kMemory};
		expect(cached.adopt(built.header(key), built.samples())).to_equal(Error::NONE);
		expect(cached.view().frames).to_equal(built.view().frames);
		expect(std::vector<int16_t>(cached.samples().begin(), cached.samples().end()))
		    .to_equal(std::vector<int16_t>(built.samples().begin(), built.samples().end()));
		for (std::size_t b = 0; b < deluge::dsp::fp::kSawBands; ++b) {
			expect(cached.view().gain[b]).to_equal(built.view().gain[b]);
		}
		expect(cached.note()).to_equal(FloatTable::LoadNote::FROM_CACHE);
	});
});

CPPSPEC_SPEC(float_table)
