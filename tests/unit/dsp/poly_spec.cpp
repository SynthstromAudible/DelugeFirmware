// Poly<K, N>: every lane, configured with its own settings, equals Mono<K> with those settings, bit for bit, at
// N = 2 and 4, for OnePole, Svf (every mode) and Smoother (both modes), on noise and on an impulse decaying through the
// flush-to-zero range; a fresh Poly has every lane parked; a parked lane changes no other; configure mid-stream takes
// effect at the next block; reset and parking run a kernel's reset quirk as Mono's reset does; a kernel declaring a
// loop state is no poly kernel.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"
#include "dsp/float/filter/ladder.h"
#include "dsp/float/filter/one_pole.h"
#include "dsp/float/filter/smoother.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/blep_oscillator.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/table_oscillator.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <tuple>
#include <type_traits>
#include <vector>

#include "run_kernels.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its twin built with unsafe-math float
// flags (poly_unsafe_math_spec) compares the kernels against IEEE order. The headers above pin themselves.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace nested_test {
template <class V>
struct Inner {
	V a{};
	V b{};
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
	static constexpr auto fields = std::tuple{&Inner::a, &Inner::b};
};
template <class V>
struct Outer {
	std::array<Inner<V>, 3> items{};
	Inner<V> one{};
	V x{};
	int tag = 7; // not a field: untouched by set_lane
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
	static constexpr auto fields = std::tuple{&Outer::items, &Outer::one, &Outer::x};
};
} // namespace nested_test

namespace quirk_test {
/// A leaky integrator whose reset quirk starts it at 1, not at StateT{}: Poly must run the quirk on a lane as Mono runs
/// it on its one copy.
struct ResetToOne {
	using value_type = f32;
	using step_type = f32;

	struct Settings {
		f32 leak = 0.5f;
	};
	template <class V>
	struct CoefficientsT {
		V leak{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::leak};
	};
	using Coefficients = CoefficientsT<f32>;
	template <class V>
	struct StateT {
		V level{};
		V last{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::level, &StateT::last};
	};
	using State = StateT<f32>;

	[[nodiscard]] static Coefficients coefficients(const Settings& settings) { return {.leak = settings.leak}; }
	static void reset(State& s) {
		s = State{};
		s.level = 1.f;
	}
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
		s.last = x;
		s.level = (s.level * c.leak) + x;
		return s.level;
	}
};
static_assert(poly_kernel<ResetToOne>);

/// ResetToOne stepping a loop state, the `level` member alone: a kernel Mono can run, but no poly kernel, since Poly,
/// Bank and a chain on packed lanes step a lane's whole State.
struct LevelLoopState : ResetToOne {
	static constexpr auto kLoopState = &State::level;
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, V& level,
	                                                   std::type_identity_t<V> x) {
		level = (level * c.leak) + x;
		return level;
	}
};
static_assert(processor_kernel<LevelLoopState>);
static_assert(!poly_kernel<LevelLoopState>);
} // namespace quirk_test

namespace mix_test {
/// A two-input mixer with a leaky memory: y = a·ga + b·gb + 0.5·y. Poly must feed each lane both of its inputs.
struct TestMix {
	using value_type = f32;
	using step_type = f32;

	struct Settings {
		f32 ga = 1.f;
		f32 gb = 1.f;
	};
	template <class V>
	struct CoefficientsT {
		V ga{};
		V gb{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::ga, &CoefficientsT::gb};
	};
	using Coefficients = CoefficientsT<f32>;
	template <class V>
	struct StateT {
		V y{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::y};
	};
	using State = StateT<f32>;

	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.ga = settings.ga, .gb = settings.gb};
	}
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, StateT<V>& s,
	                                                   std::type_identity_t<V> a, std::type_identity_t<V> b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.y = (a * c.ga) + (b * c.gb) + (V{0.5f} * s.y);
		return s.y;
	}
};
static_assert(mixer_kernel<TestMix>);
static_assert(poly_kernel<TestMix>);
} // namespace mix_test

namespace {

/// Runs @p blocks blocks of @p block samples through a Poly and N Monos configured by @p settings_for, and expects
/// every unparked lane's output, and its state, to equal its Mono's bit for bit.
template <class K, std::size_t N, class SettingsFor>
void expect_lanes_equal_mono(auto& self, SettingsFor settings_for, uint32_t seed, std::size_t block = 128,
                             std::size_t parked_lane = N) {
	constexpr std::size_t kBlocks = 3;
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> in{}, out{}, ref{};
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	for (std::size_t l = 0; l < N; ++l) {
		poly.configure(l, settings_for(l));
		mono[l].configure(settings_for(l));
		in[l].resize(block * kBlocks);
		for (f32& x : in[l]) {
			x = d(rng);
		}
		out[l].resize(in[l].size());
		ref[l].resize(in[l].size());
	}
	if (parked_lane < N) {
		poly.park(parked_lane);
	}
	for (std::size_t b = 0; b < kBlocks; ++b) {
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			is[l] = fp::Signal{in[l]}.subspan(b * block, block);
			os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
			mono[l].render_block(is[l], fp::Buffer{ref[l]}.subspan(b * block, block));
		}
		poly.render_block(is, os);
	}
	for (std::size_t l = 0; l < N; ++l) {
		if (l == parked_lane) {
			expect(poly.parked(l)).to_be_true();
			// A parked lane is at rest.
			const auto s = poly.state(l);
			expect(std::bit_cast<std::array<uint32_t, sizeof(s) / 4>>(s))
			    .to_equal(std::bit_cast<std::array<uint32_t, sizeof(s) / 4>>(typename K::State{}));
			continue;
		}
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			expect(std::bit_cast<uint32_t>(out[l][i])).to_equal(std::bit_cast<uint32_t>(ref[l][i]));
		}
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint32_t, sizeof(ps) / 4>>(ps))
		    .to_equal(std::bit_cast<std::array<uint32_t, sizeof(ms) / 4>>(ms));
	}
}

/// Runs @p blocks blocks of a generator through a Poly and N Monos configured by @p settings_for, and expects every
/// lane's output, and its state, to equal its Mono's bit for bit.
template <class K, std::size_t N, class SettingsFor>
void expect_generator_lanes_equal_mono(auto& self, SettingsFor settings_for, std::size_t block = 128) {
	constexpr std::size_t kBlocks = 3;
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> out{}, ref{};
	for (std::size_t l = 0; l < N; ++l) {
		poly.configure(l, settings_for(l));
		mono[l].configure(settings_for(l));
		out[l].resize(block * kBlocks);
		ref[l].resize(block * kBlocks);
	}
	for (std::size_t b = 0; b < kBlocks; ++b) {
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
			mono[l].render_block(fp::Buffer{ref[l]}.subspan(b * block, block));
		}
		poly.render_block(os);
	}
	for (std::size_t l = 0; l < N; ++l) {
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			expect(std::bit_cast<uint32_t>(out[l][i])).to_equal(std::bit_cast<uint32_t>(ref[l][i]));
		}
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint32_t, sizeof(ps) / 4>>(ps))
		    .to_equal(std::bit_cast<std::array<uint32_t, sizeof(ms) / 4>>(ms));
	}
}

/// Whether two states, plain structs of floats, are bit-identical.
template <class S>
bool same_bits(const S& a, const S& b) {
	return std::memcmp(&a, &b, sizeof(S)) == 0;
}

constexpr uint32_t kSentinel = 0x7fc12345U; ///< The bit pattern parked lanes' outputs are prefilled with.

/// Five blocks of @p block samples with every lane reconfigured from @p settings_for(lane, block) before each block,
/// lane @p parked_lane parked before block @p park_block and un-parked (by its configure) before block
/// @p unpark_block. Unparked lanes' outputs and states must equal their Monos' bit for bit; a parked lane's state is
/// State{} and its output span is left unwritten, or empty when @p empty_when_parked.
template <class K, std::size_t N, class SettingsFor>
void expect_scenario_equals_mono(auto& self, SettingsFor settings_for, std::size_t block, std::size_t parked_lane,
                                 std::size_t park_block, std::size_t unpark_block, bool empty_when_parked) {
	constexpr std::size_t kBlocks = 5;
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::mt19937 rng{park_block * 31 + block};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	for (std::size_t b = 0; b < kBlocks; ++b) {
		std::array<std::vector<f32>, N> in{}, out{}, ref{};
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			if (b == park_block && l == parked_lane) {
				poly.park(l);
				mono[l].reset();
				expect(same_bits(poly.state(l), typename K::State{})).to_be_true();
			}
			if (!(l == parked_lane && b >= park_block && b < unpark_block)) {
				poly.configure(l, settings_for(l, b));
				mono[l].configure(settings_for(l, b));
			}
			in[l].resize(block);
			for (f32& x : in[l]) {
				x = d(rng);
			}
			out[l].assign(block, std::bit_cast<f32>(kSentinel));
			ref[l].resize(block);
			is[l] = fp::Signal{in[l]};
			os[l] = fp::Buffer{out[l]};
			if (poly.parked(l) && empty_when_parked) {
				is[l] = {};
				os[l] = {};
			}
		}
		poly.render_block(is, os);
		for (std::size_t l = 0; l < N; ++l) {
			if (poly.parked(l)) {
				expect(same_bits(poly.state(l), typename K::State{})).to_be_true();
				for (const f32 x : out[l]) {
					expect(std::bit_cast<uint32_t>(x)).to_equal(kSentinel);
				}
				continue;
			}
			mono[l].render_block(fp::Signal{in[l]}, fp::Buffer{ref[l]});
			for (std::size_t i = 0; i < block; ++i) {
				expect(std::bit_cast<uint32_t>(out[l][i])).to_equal(std::bit_cast<uint32_t>(ref[l][i]));
			}
			expect(same_bits(poly.state(l), mono[l].state())).to_be_true();
		}
	}
}

/// An impulse into every lane (lane l's of height 1/(l + 1)), then silence, for @p blocks blocks of 128, each lane
/// configured from @p settings_for(lane, block) before each block. Every lane's output and state must equal its Mono's
/// bit for bit all the way down, through the smallest normals, where flush-to-zero flushes the products to zero.
template <class K, std::size_t N, class SettingsFor>
void expect_decay_equals_mono(auto& self, SettingsFor settings_for, std::size_t blocks) {
	constexpr std::size_t kDecayBlock = 128;
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> in{}, out{}, ref{};
	for (std::size_t l = 0; l < N; ++l) {
		in[l].assign(kDecayBlock * blocks, 0.f);
		in[l][0] = 1.f / static_cast<f32>(l + 1);
		out[l].resize(in[l].size());
		ref[l].resize(in[l].size());
	}
	for (std::size_t b = 0; b < blocks; ++b) {
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			is[l] = fp::Signal{in[l]}.subspan(b * kDecayBlock, kDecayBlock);
			os[l] = fp::Buffer{out[l]}.subspan(b * kDecayBlock, kDecayBlock);
			mono[l].render_block(is[l], fp::Buffer{ref[l]}.subspan(b * kDecayBlock, kDecayBlock));
		}
		poly.render_block(is, os);
	}
	for (std::size_t l = 0; l < N; ++l) {
		f32 smallest = 1.f;
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			expect(std::bit_cast<uint32_t>(out[l][i])).to_equal(std::bit_cast<uint32_t>(ref[l][i]));
			if (ref[l][i] != 0.f) {
				smallest = std::min(smallest, std::fabs(ref[l][i]));
			}
		}
		// The decay reached the range where a product of the state and a gain below 1 is subnormal.
		expect(smallest).to_be_less_than(1e-37f);
		expect(same_bits(poly.state(l), mono[l].state())).to_be_true();
	}
}

/// Runs three blocks of @p block samples through a Poly of TestMix and N Monos, each lane with its own gains and seeded
/// inputs, and expects every unparked lane's output and state to equal its Mono's bit for bit, and a parked lane's
/// output to stay unwritten.
template <std::size_t N>
void expect_mixer_lanes_equal_mono(auto& self, uint32_t seed, std::size_t block, std::size_t parked_lane = N) {
	using K = mix_test::TestMix;
	constexpr std::size_t kBlocks = 3;
	constexpr f32 kUnwritten = 1234.5f;
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> a{}, b{}, out{}, ref{};
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	for (std::size_t l = 0; l < N; ++l) {
		const K::Settings settings{.ga = 0.25f * static_cast<f32>(l + 1), .gb = -0.5f + (0.3f * static_cast<f32>(l))};
		poly.configure(l, settings);
		mono[l].configure(settings);
		a[l].resize(block * kBlocks);
		b[l].resize(block * kBlocks);
		for (std::size_t i = 0; i < a[l].size(); ++i) {
			a[l][i] = d(rng);
			b[l][i] = d(rng);
		}
		out[l].assign(a[l].size(), kUnwritten);
		ref[l].resize(a[l].size());
	}
	if (parked_lane < N) {
		poly.park(parked_lane);
	}
	for (std::size_t k = 0; k < kBlocks; ++k) {
		std::array<fp::Signal, N> as{}, bs{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			as[l] = fp::Signal{a[l]}.subspan(k * block, block);
			bs[l] = fp::Signal{b[l]}.subspan(k * block, block);
			os[l] = fp::Buffer{out[l]}.subspan(k * block, block);
			mono[l].render_block(as[l], bs[l], fp::Buffer{ref[l]}.subspan(k * block, block));
		}
		poly.render_block(as, bs, os);
	}
	for (std::size_t l = 0; l < N; ++l) {
		if (l == parked_lane) {
			for (const f32 x : out[l]) {
				expect(x).to_equal(kUnwritten);
			}
			expect(same_bits(poly.state(l), K::State{})).to_be_true();
			continue;
		}
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			expect(std::bit_cast<uint32_t>(out[l][i])).to_equal(std::bit_cast<uint32_t>(ref[l][i]));
		}
		expect(same_bits(poly.state(l), mono[l].state())).to_be_true();
	}
}

template <std::size_t N>
void poly_specs(auto& self) {
	// clang-format off
	it("steps each OnePole lane exactly as Mono with its own cutoff", _ {
		for (uint32_t seed = 0; seed < 8; ++seed) {
			expect_lanes_equal_mono<fp::OnePole, N>(self,
			    [seed](std::size_t l) {
				    return fp::OnePole::Settings{.cutoff = 0.001f + (0.07f * static_cast<f32>((l + seed) % 7)),
				                                 .mode = fp::OnePole::Mode::HIGH_PASS};
			    },
			    seed);
		}
	});
	it("steps each Svf lane exactly as Mono with its own cutoff and Q, in every mode", _ {
		for (const auto mode : {fp::Svf::Mode::LOW_PASS, fp::Svf::Mode::BAND_PASS, fp::Svf::Mode::HIGH_PASS,
		                        fp::Svf::Mode::NOTCH}) {
			for (uint32_t seed = 0; seed < 8; ++seed) {
				expect_lanes_equal_mono<fp::Svf, N>(self,
				    [seed, mode](std::size_t l) {
					    return fp::Svf::Settings{.cutoff = 0.002f + (0.06f * static_cast<f32>((l + seed) % 5)),
					                             .q = 0.6f + static_cast<f32>((l * 3 + seed) % 9), .mode = mode};
				    },
				    seed);
			}
		}
	});
	it("steps each Ladder lane exactly as Mono with its own response, morph, cutoff and resonance, in both flavours", _ {
		using Response = fp::Ladder::Response;
		constexpr std::array kResponses{Response::LP24, Response::LP12, Response::HP, Response::BP};
		for (const auto mode : {fp::Ladder::Mode::CLEAN, fp::Ladder::Mode::DRIVE}) {
			for (uint32_t seed = 0; seed < 8; ++seed) {
				expect_lanes_equal_mono<fp::Ladder, N>(self,
				    [seed, mode, &kResponses](std::size_t l) {
					    return fp::Ladder::Settings{
					        .cutoff = 0.002f + (0.06f * static_cast<f32>((l + seed) % 5)),
					        .resonance = 0.5f * static_cast<f32>((l * 3 + seed) % 10),
					        .drive = 1.f + static_cast<f32>((l + (2 * seed)) % 4),
					        .compensate = ((l + seed) % 2) == 0,
					        .response = kResponses[(l + seed) % 4],
					        .morph_to = kResponses[(l + seed + 1) % 4],
					        .morph = 0.25f * static_cast<f32>((l + seed) % 5),
					        .mode = mode};
				    },
				    seed, 37);
			}
		}
	});
	it("decays each lane from an impulse through the flush-to-zero range exactly as Mono", _ {
		expect_decay_equals_mono<fp::OnePole, N>(self,
		    [](std::size_t l, std::size_t /*b*/) {
			    return fp::OnePole::Settings{.cutoff = 0.05f + (0.03f * static_cast<f32>(l))};
		    },
		    4);
		for (const auto mode : {fp::Svf::Mode::LOW_PASS, fp::Svf::Mode::BAND_PASS, fp::Svf::Mode::HIGH_PASS,
		                        fp::Svf::Mode::NOTCH}) {
			expect_decay_equals_mono<fp::Svf, N>(self,
			    [mode](std::size_t l, std::size_t /*b*/) {
				    return fp::Svf::Settings{.cutoff = 0.05f + (0.02f * static_cast<f32>(l)),
				                             .q = 0.6f + (0.2f * static_cast<f32>(l)), .mode = mode};
			    },
			    8);
		}
		// The smoother jumps to the lane's height in the first block, then decays toward zero.
		expect_decay_equals_mono<fp::Smoother, N>(self,
		    [](std::size_t l, std::size_t b) {
			    return b == 0 ? fp::Smoother::Settings{.target = 1.f / static_cast<f32>(l + 1), .time = 0.f}
			                  : fp::Smoother::Settings{.target = 0.f, .time = 3.f + static_cast<f32>(l)};
		    },
		    8);
	});
	it("steps each OnePole lane exactly as Mono over a block that is not a multiple of N", _ {
		expect_lanes_equal_mono<fp::OnePole, N>(self,
		    [](std::size_t l) {
			    return fp::OnePole::Settings{.cutoff = 0.02f + (0.05f * static_cast<f32>(l)),
			                                 .mode = fp::OnePole::Mode::LOW_PASS};
		    },
		    3, 125);
	});
	it("steps each exponential Smoother lane exactly as Mono with its own target", _ {
		expect_lanes_equal_mono<fp::Smoother, N>(self,
		    [](std::size_t l) {
			    return fp::Smoother::Settings{.target = -0.5f + (0.3f * static_cast<f32>(l)), .time = 20.f + static_cast<f32>(l),
			                                  .mode = fp::Smoother::Mode::EXPONENTIAL};
		    },
		    5);
	});
	it("steps each linear Smoother lane exactly as Mono with its own target, block by block", _ {
		for (const std::size_t block : {128uz, 125uz, 7uz, 1uz}) {
			expect_lanes_equal_mono<fp::Smoother, N>(self,
			    [](std::size_t l) {
				    return fp::Smoother::Settings{.target = 0.9f - (0.45f * static_cast<f32>(l)), .time = 0.f,
				                                  .mode = fp::Smoother::Mode::LINEAR};
			    },
			    11, block);
		}
	});
	it("steps each BlepOscillator saw lane exactly as Mono at its own pitch, block by block", _ {
		for (const std::size_t block : {128uz, 125uz, 7uz}) {
			expect_generator_lanes_equal_mono<fp::BlepOscillator, N>(self,
			    [](std::size_t l) {
				    return fp::BlepOscillator::Settings{.frequency = 0.013f + (0.11f * static_cast<f32>(l)),
				                                        .mode = fp::BlepOscillator::Mode::SAW};
			    },
			    block);
		}
	});
	it("steps each BlepOscillator pulse lane exactly as Mono at its own pitch and width", _ {
		for (const std::size_t block : {128uz, 125uz}) {
			expect_generator_lanes_equal_mono<fp::BlepOscillator, N>(self,
			    [](std::size_t l) {
				    return fp::BlepOscillator::Settings{.frequency = 0.021f + (0.09f * static_cast<f32>(l)),
				                                        .width = 0.1f + (0.2f * static_cast<f32>(l)),
				                                        .mode = fp::BlepOscillator::Mode::PULSE};
			    },
			    block);
		}
	});
	it("steps each TableOscillator lane, a kernel without modes, exactly as Mono, each in its own band", _ {
		fp::build_saw_bands();
		for (const std::size_t block : {128uz, 125uz, 7uz}) {
			expect_generator_lanes_equal_mono<fp::TableOscillator, N>(self,
			    [](std::size_t l) {
				    return fp::TableOscillator::Settings{.frequency = 0.0007f * static_cast<f32>(1 << (2 * l))};
			    },
			    block);
		}
	});
	it("steps a mixer lane exactly as Mono, each lane with its own two inputs", _ {
		expect_mixer_lanes_equal_mono<N>(self, 21, 128);
		expect_mixer_lanes_equal_mono<N>(self, 22, 7);
		expect_mixer_lanes_equal_mono<N>(self, 23, 0);
	});
	it("feeds a parked mixer lane zero and leaves its output unwritten", _ {
		expect_mixer_lanes_equal_mono<N>(self, 24, 128, 1);
		expect_mixer_lanes_equal_mono<N>(self, 25, 7, 0);
	});
	it("leaves the other lanes unchanged when one is parked", _ {
		expect_lanes_equal_mono<fp::OnePole, N>(self,
		    [](std::size_t l) { return fp::OnePole::Settings{.cutoff = 0.01f * static_cast<f32>(l + 1)}; }, 9, 128, 1);
	});
	it("leaves the other lanes unchanged when a linear Smoother lane is parked", _ {
		expect_lanes_equal_mono<fp::Smoother, N>(self,
		    [](std::size_t l) {
			    return fp::Smoother::Settings{.target = 0.2f * static_cast<f32>(l + 1), .mode = fp::Smoother::Mode::LINEAR};
		    },
		    4, 125, 0);
	});
	it("takes a lane parked mid-stream to rest and leaves the others equal to Mono", _ {
		for (const bool empty : {false, true}) {
			for (const std::size_t block : {128uz, 126uz}) {
				expect_scenario_equals_mono<fp::OnePole, N>(
				    self,
				    [](std::size_t l, std::size_t /*b*/) {
					    return fp::OnePole::Settings{.cutoff = 0.03f * static_cast<f32>(l + 1)};
				    },
				    block, N - 1, 2, 5, empty);
				expect_scenario_equals_mono<fp::Smoother, N>(
				    self,
				    [](std::size_t l, std::size_t /*b*/) {
					    return fp::Smoother::Settings{.target = 0.3f * static_cast<f32>(l + 1), .mode = fp::Smoother::Mode::LINEAR};
				    },
				    block, 0, 2, 5, empty);
			}
		}
	});
	it("runs a lane that is configured again after parking exactly as Mono from rest", _ {
		for (const bool empty : {false, true}) {
			expect_scenario_equals_mono<fp::OnePole, N>(
			    self,
			    [](std::size_t l, std::size_t /*b*/) {
				    return fp::OnePole::Settings{.cutoff = 0.02f * static_cast<f32>(l + 2)};
			    },
			    126, 1, 1, 3, empty);
			expect_scenario_equals_mono<fp::Smoother, N>(
			    self,
			    [](std::size_t l, std::size_t b) {
				    return fp::Smoother::Settings{.target = 0.2f * static_cast<f32>(l) - 0.1f * static_cast<f32>(b),
				                                  .mode = fp::Smoother::Mode::LINEAR};
			    },
			    126, 1, 1, 3, empty);
		}
	});
	it("applies a Smoother configure made between blocks at the next block, in both modes", _ {
		for (const auto mode : {fp::Smoother::Mode::EXPONENTIAL, fp::Smoother::Mode::LINEAR}) {
			expect_scenario_equals_mono<fp::Smoother, N>(
			    self,
			    [mode](std::size_t l, std::size_t b) {
				    return fp::Smoother::Settings{.target = 0.25f * static_cast<f32>(b) - 0.2f * static_cast<f32>(l),
				                                  .time = 10.f + static_cast<f32>(3 * b + l), .mode = mode};
			    },
			    126, N, 5, 5, false);
		}
	});
	it("starts with every lane parked, so a lane never configured is never rendered", _ {
		fp::FlushToZero ftz;
		Poly<fp::OnePole, N> poly;
		for (std::size_t l = 0; l < N; ++l) {
			expect(poly.parked(l)).to_be_true();
		}
		Mono<fp::OnePole> mono;
		poly.configure(0, {.cutoff = 0.07f});
		mono.configure({.cutoff = 0.07f});
		std::vector<f32> in(125), out(125), ref(125);
		for (std::size_t i = 0; i < in.size(); ++i) {
			in[i] = std::sin(0.1f * static_cast<f32>(i));
		}
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		is[0] = fp::Signal{in};
		os[0] = fp::Buffer{out};
		poly.render_block(is, os);
		mono.render_block(fp::Signal{in}, fp::Buffer{ref});
		for (std::size_t i = 0; i < in.size(); ++i) {
			expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(ref[i]));
		}
		expect(poly.parked(0)).to_be_false();
		for (std::size_t l = 1; l < N; ++l) {
			expect(poly.parked(l)).to_be_true();
			expect(same_bits(poly.state(l), fp::OnePole::State{})).to_be_true();
		}
	});
	it("resets a lane through K's reset quirk, as Mono resets, and leaves the other lanes", _ {
		using quirk_test::ResetToOne;
		Poly<ResetToOne, N> poly;
		std::array<Mono<ResetToOne>, N> mono{};
		std::array<std::vector<f32>, N> in{}, out{};
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			const ResetToOne::Settings settings{.leak = 0.25f + (0.125f * static_cast<f32>(l))};
			poly.configure(l, settings);
			mono[l].configure(settings);
			in[l].assign(13, 0.5f - (0.25f * static_cast<f32>(l)));
			out[l].resize(13);
			is[l] = fp::Signal{in[l]};
			os[l] = fp::Buffer{out[l]};
			std::vector<f32> sink(13);
			mono[l].render_block(is[l], fp::Buffer{sink});
		}
		poly.render_block(is, os);
		poly.reset(1);
		mono[1].reset();
		expect(poly.state(1).level).to_equal(1.f);
		for (std::size_t l = 0; l < N; ++l) {
			expect(same_bits(poly.state(l), mono[l].state())).to_be_true();
		}
	});
	it("returns a parked lane to K's reset quirk after every block, as Mono resets", _ {
		using quirk_test::ResetToOne;
		Poly<ResetToOne, N> poly;
		Mono<ResetToOne> rest;
		rest.reset();
		std::array<std::vector<f32>, N> in{}, out{};
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, {.leak = 0.5f});
			in[l].assign(9, 0.75f);
			out[l].resize(9);
			is[l] = fp::Signal{in[l]};
			os[l] = fp::Buffer{out[l]};
		}
		poly.park(0);
		expect(same_bits(poly.state(0), rest.state())).to_be_true();
		poly.render_block(is, os);
		expect(same_bits(poly.state(0), rest.state())).to_be_true();
		expect(same_bits(poly.state(1), rest.state())).to_be_false();
	});
	it("un-parks a lane when it is configured", _ {
		Poly<fp::OnePole, N> poly;
		poly.configure(0, {.cutoff = 0.1f});
		poly.park(0);
		expect(poly.parked(0)).to_be_true();
		poly.configure(0, {.cutoff = 0.1f});
		expect(poly.parked(0)).to_be_false();
	});
	it("applies a configure made between blocks at the next block", _ {
		fp::FlushToZero ftz;
		Poly<fp::OnePole, N> poly;
		Mono<fp::OnePole> mono;
		poly.configure(0, {.cutoff = 0.05f});
		mono.configure({.cutoff = 0.05f});
		std::vector<f32> in(64, 1.f), a(64), b(64);
		for (int block = 0; block < 2; ++block) {
			std::array<fp::Signal, N> is{};
			std::array<fp::Buffer, N> os{};
			std::vector<f32> sink(64);
			for (std::size_t l = 0; l < N; ++l) {
				poly.configure(l, {.cutoff = l == 0 ? 0.05f + (0.1f * static_cast<f32>(block)) : 0.2f});
				is[l] = fp::Signal{in};
				os[l] = l == 0 ? fp::Buffer{a} : fp::Buffer{sink};
			}
			mono.configure({.cutoff = 0.05f + (0.1f * static_cast<f32>(block))});
			mono.render_block(fp::Signal{in}, fp::Buffer{b});
			poly.render_block(is, os);
			for (std::size_t i = 0; i < 64; ++i) {
				expect(std::bit_cast<uint32_t>(a[i])).to_equal(std::bit_cast<uint32_t>(b[i]));
			}
		}
	});
	it("moves a lane through arrays and nested field structs", _ {
		using nested_test::Outer;
		const auto make = [](f32 base) {
			Outer<f32> o;
			f32 v = base;
			for (auto& item : o.items) {
				item.a = v++;
				item.b = v++;
			}
			o.one.a = v++;
			o.one.b = v++;
			o.x = v;
			return o;
		};
		const auto same = [](const Outer<f32>& p, const Outer<f32>& q) {
			const auto b = [](f32 x) { return std::bit_cast<uint32_t>(x); };
			bool eq = b(p.x) == b(q.x) && b(p.one.a) == b(q.one.a) && b(p.one.b) == b(q.one.b);
			for (std::size_t k = 0; k < 3; ++k) {
				eq = eq && b(p.items[k].a) == b(q.items[k].a) && b(p.items[k].b) == b(q.items[k].b);
			}
			return eq;
		};
		Outer<Pack<f32, N>> packed;
		for (std::size_t l = 0; l < N; ++l) {
			set_lane(packed, l, make(10.f * static_cast<f32>(l + 1)));
		}
		for (std::size_t l = 0; l < N; ++l) {
			expect(same(get_lane<Outer<f32>>(packed, l), make(10.f * static_cast<f32>(l + 1)))).to_be_true();
		}
		Outer<f32> changed = make(-5.f);
		changed.tag = 99;
		set_lane(packed, 0, changed);
		expect(same(get_lane<Outer<f32>>(packed, 0), make(-5.f))).to_be_true();
		for (std::size_t l = 1; l < N; ++l) {
			expect(same(get_lane<Outer<f32>>(packed, l), make(10.f * static_cast<f32>(l + 1)))).to_be_true();
		}
		expect(packed.tag).to_equal(7);
		expect(get_lane<Outer<f32>>(packed, 0).tag).to_equal(7);
	});
	it("reads back each lane's state, and resets one lane alone", _ {
		fp::FlushToZero ftz;
		Poly<fp::OnePole, N> poly;
		std::array<Mono<fp::OnePole>, N> mono{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, {.cutoff = 0.1f});
			mono[l].configure({.cutoff = 0.1f});
		}
		std::array<std::vector<f32>, N> in{}, out{};
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			in[l].assign(16, 0.25f + (static_cast<f32>(l) * 0.25f));
			out[l].resize(16);
			is[l] = fp::Signal{in[l]};
			os[l] = fp::Buffer{out[l]};
			std::vector<f32> sink(16);
			mono[l].render_block(is[l], fp::Buffer{sink});
		}
		poly.render_block(is, os);
		for (std::size_t l = 0; l < N; ++l) {
			expect(std::bit_cast<uint32_t>(poly.state(l).s)).to_equal(std::bit_cast<uint32_t>(mono[l].state().s));
			expect(poly.state(l).s).to_be_greater_than(0.f);
		}
		poly.reset(1);
		expect(poly.state(1).s).to_equal(0.f);
		expect(poly.state(0).s).to_be_greater_than(0.f);
	});
	it("splits a block at the least run of its lanes, each lane as a Mono stepped at that split", _ {
		using run_test::Periodic;
		const std::array<f32, 4> periods{7.f, 5.f, 0.f, 33.f};
		Poly<Periodic, N> poly;
		std::array<Periodic::Coefficients, N> c{};
		std::array<Periodic::State, N> s{};
		std::array<std::vector<f32>, N> out{};
		std::array<std::vector<f32>, N> want{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, {.period = periods[l]});
			c[l] = Periodic::coefficients({.period = periods[l]});
			poly.template on<&Periodic::start>(l);
			Periodic::start(c[l], s[l]);
		}
		for (const std::size_t n : {std::size_t{128}, std::size_t{1}, std::size_t{0}, std::size_t{37}}) {
			std::array<fp::Buffer, N> os{};
			for (std::size_t l = 0; l < N; ++l) {
				out[l].assign(n, -1.f);
				want[l].clear();
				os[l] = fp::Buffer{out[l]};
			}
			poly.render_block(os);
			for (std::size_t i = 0; i < n;) {
				std::size_t m = n - i;
				for (std::size_t l = 0; l < N; ++l) {
					m = std::min(m, Periodic::run_length(c[l], s[l], n - i));
				}
				for (std::size_t l = 0; l < N; ++l) {
					Periodic::prepare_run(c[l], s[l], m);
					for (std::size_t t = 0; t < m; ++t) {
						want[l].push_back(Periodic::step(c[l], EmptyBlock{}, s[l]));
					}
				}
				i += m;
			}
			for (std::size_t l = 0; l < N; ++l) {
				expect(out[l]).to_equal(want[l]);
				expect(poly.state(l).asked).to_equal(s[l].asked);
			}
		}
	});
	it("keeps what a step does not name across a run, and gives the loop only what it does", _ {
		Poly<run_test::Sparse, N> poly;
		Mono<run_test::Sparse> mono;
		mono.configure({.scale = 2.f});
		std::array<std::vector<f32>, N> out{};
		std::array<fp::Buffer, N> os{};
		std::vector<f32> alone(20);
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, {.scale = 2.f});
			out[l].resize(20);
			os[l] = fp::Buffer{out[l]};
		}
		for (int32_t block = 0; block < 3; ++block) {
			poly.render_block(os);
			mono.render_block(fp::Buffer{alone});
			for (std::size_t l = 0; l < N; ++l) {
				expect(out[l]).to_equal(alone);
				expect(poly.state(l).kept).to_equal(static_cast<f32>((block + 1) * 20));
			}
		}
	});
	it("is not split by a parked lane, which is at rest", _ {
		Poly<run_test::Periodic, N> poly;
		poly.configure(0, {.period = 0.f});
		poly.configure(1, {.period = 1.f});
		poly.template on<&run_test::Periodic::start>(1);
		poly.park(1);
		std::array<std::vector<f32>, N> out{};
		std::array<fp::Buffer, N> os{};
		out[0].resize(40);
		os[0] = fp::Buffer{out[0]};
		poly.render_block(os);
		expect(poly.state(0).prepared).to_equal(1.f);
	});
	// clang-format on
}

} // namespace

// clang-format off
describe poly_spec_body("Poly<K, N>", ${
	context("at N = 2", _ { poly_specs<2>(self); });
	context("at N = 4", _ { poly_specs<4>(self); });
});
// clang-format on

DELUGE_SPEC(poly_spec, poly_spec_body)
