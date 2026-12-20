#include "dsp/core/buffer_view.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/fixed/shaping/wavefolder.h"
#include "reference_wavefold.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;

static_assert(processor_kernel<Wavefolder>);
static_assert(!std::is_polymorphic_v<Wavefolder>);

namespace {
/// The folder for @p amount, Q31 raw.
Mono<Wavefolder> folder_at(int32_t amount) {
	return Mono<Wavefolder>{Wavefolder::Settings{.amount = Q<31>::from_raw(amount)}};
}

/// A block of full-range noise, so every fold region is visited.
std::vector<int32_t> noise_block(uint32_t seed, std::size_t n) {
	SeededNoise noise{seed};
	std::vector<int32_t> out(n);
	for (auto& s : out) {
		s = noise.render();
	}
	return out;
}
} // namespace

// clang-format off
describe wavefolder("the wavefolder", ${
	it("folds every sample as the voice always has, at every amount", _ {
		int32_t mismatches = 0;
		for (int32_t amount : {int32_t{0}, int32_t{1}, int32_t{1 << 20}, int32_t{0x20000000}, int32_t{0x40000000}, int32_t{0x7FFFFFFF}}) {
			auto expected = noise_block(9 + static_cast<uint32_t>(amount), 257);
			auto actual = expected;
			reference_wavefold::foldBufferPolyApproximation(expected.data(), expected.data() + expected.size(), amount);
			folder_at(amount).render_block(typed_view(std::span{actual}), typed_view(std::span{actual}));
			mismatches += expected != actual ? 1 : 0;
		}
		expect(mismatches).to_equal(0);
	});

	it("renders a block as it renders each sample", _ {
		const auto in = noise_block(3, 64);
		std::vector<int32_t> block(64);
		Mono<Wavefolder> folder = folder_at(0x30000000);
		folder.render_block(typed_view(std::span{in}), typed_view(std::span{block}));
		int32_t mismatches = 0;
		for (std::size_t i = 0; i < in.size(); i++) {
			mismatches += block[i] != folder.render(Q<31>::from_raw(in[i])).raw() ? 1 : 0;
		}
		expect(mismatches).to_equal(0);
	});

	it("folds silence to silence", _ {
		expect(folder_at(0x40000000).render(Q<31>{}).raw()).to_equal(0);
	});

	it("folds every sample of an odd-length stereo block in place", _ {
		// Seven interleaved frames, as the voice hands its stereo buffer over: fourteen samples
		auto expected = noise_block(21, 14);
		auto actual = expected;
		reference_wavefold::foldBufferPolyApproximation(expected.data(), expected.data() + expected.size(), 0x30000000);
		folder_at(0x30000000).render_block(typed_view(std::span{actual}), typed_view(std::span{actual}));
		expect(actual).to_equal(expected);
	});
});
// clang-format on

DELUGE_SPEC(wavefolder_spec, wavefolder)
