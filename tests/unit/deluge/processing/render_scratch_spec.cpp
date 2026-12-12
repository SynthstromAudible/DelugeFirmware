// The render scratch's accessors: each owner's rows, their sizes, and which of them share memory.

#include "processing/render_scratch.h"

#include "board_config.h" // CACHE_LINE_SIZE

#include "cppspec.hpp"

#include <cstddef>
#include <cstdint>

namespace {

namespace render = deluge::render;

constexpr std::size_t kBlock = SSI_TX_BUFFER_NUM_SAMPLES;

std::uintptr_t address(const void* p) {
	return reinterpret_cast<std::uintptr_t>(p);
}

} // namespace

// clang-format off
describe render_scratch("the render scratch", ${
	it("has four contiguous voice rows of a block each", _ {
		const auto rows = render::voice_rows();
		for (std::size_t i = 0; i < rows.size(); i++) {
			expect(rows[i].size()).to_equal(kBlock);
		}
		for (std::size_t i = 0; i + 1 < rows.size(); i++) {
			expect(address(rows[i + 1].data())).to_equal(address(rows[i].data() + kBlock));
		}
	});

	it("lends rows 1 and 2 as the stretch temp, room for a stereo source's block", _ {
		expect(address(render::stretch_temp().data())).to_equal(address(render::voice_rows()[1].data()));
		expect(render::stretch_temp().size()).to_equal(2 * kBlock);
	});

	it("lends rows 2 and 3 as one stereo scratch", _ {
		expect(address(render::stereo_scratch().data())).to_equal(address(render::voice_rows()[2].data()));
		expect(render::stereo_scratch().size()).to_equal(2 * kBlock);
	});

	it("captures the output over the whole scratch", _ {
		expect(render::output_capture().size()).to_equal(2 * kBlock);
		expect(address(render::output_capture().data())).to_equal(address(render::voice_rows()[0].data()));
	});

	it("keeps the sound mix apart from the rows", _ {
		const auto mix = render::sound_mix();
		expect(mix.size()).to_equal(2 * kBlock);
		const std::uintptr_t rows_begin = address(render::voice_rows()[0].data());
		const std::uintptr_t rows_end = address(render::voice_rows()[3].data() + kBlock);
		const std::uintptr_t mix_begin = address(mix.data());
		const std::uintptr_t mix_end = address(mix.data() + mix.size());
		const bool apart = mix_end <= rows_begin || mix_begin >= rows_end;
		expect(apart).to_be_true();
	});

	it("aligns every accessor's start to a cache line", _ {
		expect(address(render::voice_rows()[0].data()) % CACHE_LINE_SIZE).to_equal(std::uintptr_t{0});
		expect(address(render::stretch_temp().data()) % CACHE_LINE_SIZE).to_equal(std::uintptr_t{0});
		expect(address(render::stereo_scratch().data()) % CACHE_LINE_SIZE).to_equal(std::uintptr_t{0});
		expect(address(render::sound_mix().data()) % CACHE_LINE_SIZE).to_equal(std::uintptr_t{0});
		expect(address(render::output_capture().data()) % CACHE_LINE_SIZE).to_equal(std::uintptr_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(render_scratch)
