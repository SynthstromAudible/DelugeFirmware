#include "dsp/core/fixed_point_names.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/stereo.h"
#include "dsp/core/types.h"
#include "dsp/fixed/noise/cong.h"

#include <concepts>
#include <cstdint>
#include <span>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using deluge::dsp::fixed::Cong;

namespace {
/// Adds the next draw of its context to each sample: the order of draws is visible in the output.
struct AddNoise {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {};
	using Context = Cong;
	static constexpr Coefficients coefficients(const Settings& /*s*/) { return {}; }
	[[nodiscard, gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/,
	                                                    State& /*s*/, Q<31> x, Context& noise) {
		return add_wrap(x, Q<31>::from_raw(static_cast<int32_t>(noise.next() >> 8)));
	}
};
static_assert(processor_kernel<AddNoise>);
static_assert(has_context<AddNoise>);
static_assert(std::same_as<kernel_context_t<AddNoise>, Cong>);
static_assert(!lane_packable<AddNoise>);

/// The same, with no context.
struct Identity {
	using value_type = Q<31>;
	using step_type = Q<31>;
	struct Settings {};
	struct Coefficients {};
	struct State {};
	static constexpr Coefficients coefficients(const Settings& /*s*/) { return {}; }
	[[nodiscard, gnu::always_inline]] static Q<31> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/,
	                                                    State& /*s*/, Q<31> x) {
		return x;
	}
};
static_assert(processor_kernel<Identity>);
static_assert(!has_context<Identity>);

// An owner cannot forget the context: a kernel with one has no context-free block render, and one without has no
// context-taking render.
template <typename M>
concept renders_without_context =
    requires(M m, std::span<const Q<31>> in, std::span<Q<31>> out) { m.render_block(in, out); };
template <typename M>
concept renders_with_context =
    requires(M m, std::span<const Q<31>> in, std::span<Q<31>> out, Cong& c) { m.render_block(in, out, c); };
static_assert(!renders_without_context<Mono<AddNoise>> && renders_with_context<Mono<AddNoise>>);
static_assert(renders_without_context<Mono<Identity>> && !renders_with_context<Mono<Identity>>);

/// @return @p block's raw words, which CppSpec compares and prints.
std::vector<int32_t> raw_words(const std::vector<Q<31>>& block) {
	std::vector<int32_t> words;
	for (const Q<31> v : block) {
		words.push_back(v.raw());
	}
	return words;
}
} // namespace

// clang-format off
describe kernel_context("a kernel's per-block context", ${
	it("is drawn once per sample and written back after the block, under Mono", _ {
		Mono<AddNoise> mono;
		Cong noise{99};
		Cong reference{99};
		std::vector<Q<31>> block(37, Q<31>::from_raw(0));
		mono.render_block(block, block, noise);
		int32_t mismatches = 0;
		for (Q<31> v : block) {
			mismatches += v != Q<31>::from_raw(static_cast<int32_t>(reference.next() >> 8));
		}
		expect(mismatches).to_equal(0);
		expect(noise.state()).to_equal(reference.state());
	});

	it("is shared by both lanes under Stereo, left then right in every frame", _ {
		Stereo<AddNoise> stereo;
		Cong noise{7};
		Cong reference{7};
		std::vector<Q<31>> interleaved(2 * 19, Q<31>::from_raw(0));
		stereo.render_block(as_frames(interleaved), as_frames(interleaved), noise);
		int32_t mismatches = 0;
		for (Q<31> v : interleaved) { // L0 R0 L1 R1 ...: the draws in order
			mismatches += v != Q<31>::from_raw(static_cast<int32_t>(reference.next() >> 8));
		}
		expect(mismatches).to_equal(0);
		expect(noise.state()).to_equal(reference.state());
	});

	it("carries across blocks through the owner's stream", _ {
		Stereo<AddNoise> stereo;
		Cong noise{3};
		std::vector<Q<31>> first(2 * 8, Q<31>::from_raw(0));
		std::vector<Q<31>> second(2 * 8, Q<31>::from_raw(0));
		stereo.render_block(as_frames(first), as_frames(first), noise);
		stereo.render_block(as_frames(second), as_frames(second), noise);
		Stereo<AddNoise> whole;
		Cong once{3};
		std::vector<Q<31>> both(2 * 16, Q<31>::from_raw(0));
		whole.render_block(as_frames(both), as_frames(both), once);
		first.insert(first.end(), second.begin(), second.end());
		expect(raw_words(first)).to_equal(raw_words(both));
	});
});
// clang-format on

DELUGE_SPEC(kernel_context_spec, kernel_context)
