// Bank<K, N, Mix>: one input into N copies, each with its own settings, mixed: Sum equals the Mono outputs summed in
// lane order, Weighted the same with each lane's gain, StereoPair the even lanes to left and the odd to right, bit for
// bit, at N = 2 and 4, over whole groups of N samples and a tail; a Smoother bank (which prepares each block) equals
// the summed Monos, and so do OnePole and Svf banks decaying from an impulse through the flush-to-zero range; reset
// and state act on one lane; configure between blocks takes effect at the next block.

#include "dsp/core/bank.h"
#include "dsp/core/concepts.h"
#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/one_pole.h"
#include "dsp/float/filter/smoother.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/blep_oscillator.h"
#include "dsp/float/vca/vca.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

#include "run_kernels.h"
#include "scalar_lanes.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its twin built with unsafe-math float
// flags (bank_unsafe_math_spec) compares the kernels against IEEE order. The headers above pin themselves.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::size_t kBlock = 128;

[[nodiscard]] fp::Svf::Settings band(std::size_t l) {
	return {.cutoff = 0.01f * static_cast<f32>(1U << l), .q = 5.f, .mode = fp::Svf::Mode::BAND_PASS};
}

[[nodiscard]] std::vector<f32> input(std::size_t n = kBlock * 2) {
	std::mt19937 rng{11};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

template <class S>
[[nodiscard]] bool same_bits(const S& a, const S& b) {
	return std::memcmp(&a, &b, sizeof(S)) == 0;
}

/// Each lane's Mono output for the input, configured by band().
template <std::size_t N>
[[nodiscard]] std::array<std::vector<f32>, N> mono_outputs(const std::vector<f32>& in) {
	std::array<std::vector<f32>, N> r{};
	for (std::size_t l = 0; l < N; ++l) {
		Mono<fp::Svf> m;
		m.configure(band(l));
		r[l].resize(in.size());
		m.render_block(fp::Signal{in}, fp::Buffer{r[l]});
	}
	return r;
}

/// An impulse of height 1, then silence: @p n samples.
[[nodiscard]] std::vector<f32> impulse(std::size_t n) {
	std::vector<f32> v(n, 0.f);
	v[0] = 1.f;
	return v;
}

/// Runs @p in, kBlock samples at a time, through a Sum bank and N Monos, every lane reconfigured from
/// @p settings_for(lane, block) before each block, and expects the bank's output to be the Monos' outputs added in lane
/// order, and each lane's state to equal its Mono's, bit for bit.
/// @return The smallest nonzero magnitude any Mono output reached.
template <class K, std::size_t N, class SettingsFor>
f32 expect_sum_equals_monos(auto& self, SettingsFor settings_for, const std::vector<f32>& in) {
	fp::FlushToZero ftz;
	Bank<K, N, mix::Sum> bank;
	std::array<Mono<K>, N> mono{};
	f32 smallest = 1.f;
	for (std::size_t b = 0; b < in.size() / kBlock; ++b) {
		const auto is = fp::Signal{in}.subspan(b * kBlock, kBlock);
		std::array<std::vector<f32>, N> ref{};
		for (std::size_t l = 0; l < N; ++l) {
			bank.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			ref[l].resize(kBlock);
			mono[l].render_block(is, fp::Buffer{ref[l]});
			for (const f32 x : ref[l]) {
				if (x != 0.f) {
					smallest = std::min(smallest, std::fabs(x));
				}
			}
		}
		std::vector<f32> out(kBlock);
		bank.render_block(is, fp::Buffer{out});
		for (std::size_t i = 0; i < kBlock; ++i) {
			f32 expected = ref[0][i];
			for (std::size_t l = 1; l < N; ++l) {
				expected = expected + ref[l][i];
			}
			expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(expected));
		}
		for (std::size_t l = 0; l < N; ++l) {
			expect(same_bits(bank.state(l), mono[l].state())).to_be_true();
		}
	}
	return smallest;
}

template <std::size_t N>
void bank_specs(auto& self) {
	// clang-format off
	it("a generator Bank equals the sum of its Monos, in lane order", _ {
		fp::FlushToZero ftz;
		for (const std::size_t n : {kBlock * 2, kBlock - 1}) {
			Bank<fp::BlepOscillator, N, mix::Sum> bank;
			std::array<Mono<fp::BlepOscillator>, N> mono{};
			std::array<std::vector<f32>, N> ref{};
			for (std::size_t l = 0; l < N; ++l) {
				const fp::BlepOscillator::Settings settings{.frequency = 0.011f + (0.037f * static_cast<f32>(l))};
				bank.configure(l, settings);
				mono[l].configure(settings);
				ref[l].resize(n);
				mono[l].render_block(fp::Buffer{ref[l]});
			}
			std::vector<f32> out(n);
			bank.render_block(fp::Buffer{out});
			for (std::size_t i = 0; i < n; ++i) {
				f32 want = ref[0][i];
				for (std::size_t l = 1; l < N; ++l) {
					want = want + ref[l][i];
				}
				expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(want));
			}
			for (std::size_t l = 0; l < N; ++l) {
				const auto bs = bank.state(l);
				const auto ms = mono[l].state();
				expect(std::bit_cast<std::array<uint8_t, sizeof(bs)>>(bs)).to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
			}
		}
	});
	it("sums the lanes in lane order, in groups of N and in a tail", _ {
		fp::FlushToZero ftz;
		for (const std::size_t n : {kBlock * 2, kBlock - 1}) {
			const auto in = input(n);
			const auto ref = mono_outputs<N>(in);
			Bank<fp::Svf, N, mix::Sum> bank;
			for (std::size_t l = 0; l < N; ++l) {
				bank.configure(l, band(l));
			}
			std::vector<f32> out(in.size());
			bank.render_block(fp::Signal{in}, fp::Buffer{out});
			for (std::size_t i = 0; i < in.size(); ++i) {
				f32 expected = ref[0][i];
				for (std::size_t l = 1; l < N; ++l) {
					expected = expected + ref[l][i];
				}
				expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(expected));
			}
		}
	});
	it("weights each lane by its gain, multiplying then adding unfused, in groups of N and in a tail", _ {
		fp::FlushToZero ftz;
		for (const std::size_t n : {kBlock * 2, kBlock - 1}) {
			const auto in = input(n);
			const auto ref = mono_outputs<N>(in);
			Bank<fp::Svf, N, mix::Weighted> bank;
			constexpr std::array<f32, 4> gains{1.f, 0.5f, 0.25f, 2.f};
			for (std::size_t l = 0; l < N; ++l) {
				bank.configure(l, band(l));
				bank.set_gain(l, gains[l]);
			}
			std::vector<f32> out(in.size());
			bank.render_block(fp::Signal{in}, fp::Buffer{out});
			for (std::size_t i = 0; i < in.size(); ++i) {
				// The bank's order: y * gains, then the lane sum. Written with explicit temporaries so no multiply-add
				// is formed here either.
				f32 expected = ref[0][i] * gains[0];
				for (std::size_t l = 1; l < N; ++l) {
					const f32 term = ref[l][i] * gains[l];
					expected = expected + term;
				}
				expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(expected));
			}
		}
	});
	it("mixes a Weighted lane whose gain was never set at gain 1", _ {
		fp::FlushToZero ftz;
		const auto in = input();
		const auto ref = mono_outputs<N>(in);
		Bank<fp::Svf, N, mix::Weighted> bank;
		for (std::size_t l = 0; l < N; ++l) {
			bank.configure(l, band(l));
		}
		bank.set_gain(0, 0.5f);
		std::vector<f32> out(in.size());
		bank.render_block(fp::Signal{in}, fp::Buffer{out});
		for (std::size_t i = 0; i < in.size(); ++i) {
			f32 expected = ref[0][i] * 0.5f;
			for (std::size_t l = 1; l < N; ++l) {
				const f32 term = ref[l][i] * 1.f;
				expected = expected + term;
			}
			expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(expected));
		}
	});
	it("sends even lanes left and odd lanes right, in groups of N and in a tail", _ {
		fp::FlushToZero ftz;
		for (const std::size_t n : {kBlock * 2, kBlock - 1}) {
			const auto in = input(n);
			const auto ref = mono_outputs<N>(in);
			Bank<fp::Svf, N, mix::StereoPair> bank;
			for (std::size_t l = 0; l < N; ++l) {
				bank.configure(l, band(l));
			}
			std::vector<f32> left(in.size()), right(in.size());
			bank.render_block(fp::Signal{in}, fp::Buffer{left}, fp::Buffer{right});
			for (std::size_t i = 0; i < in.size(); ++i) {
				const f32 el = N == 4 ? ref[0][i] + ref[N - 2][i] : ref[0][i];
				const f32 er = N == 4 ? ref[1][i] + ref[N - 1][i] : ref[1][i];
				expect(std::bit_cast<uint32_t>(left[i])).to_equal(std::bit_cast<uint32_t>(el));
				expect(std::bit_cast<uint32_t>(right[i])).to_equal(std::bit_cast<uint32_t>(er));
			}
		}
	});
	it("steps a Smoother bank, which prepares each block, as the summed Monos in both modes", _ {
		for (const auto mode : {fp::Smoother::Mode::EXPONENTIAL, fp::Smoother::Mode::LINEAR}) {
			expect_sum_equals_monos<fp::Smoother, N>(self,
			    [mode](std::size_t l, std::size_t) {
				    return fp::Smoother::Settings{.target = 0.2f * static_cast<f32>(l + 1), .time = 10.f + static_cast<f32>(l),
				                                  .mode = mode};
			    },
			    input(kBlock * 3));
		}
	});
	it("applies a configure made between blocks at the next block", _ {
		expect_sum_equals_monos<fp::Svf, N>(self,
		    [](std::size_t l, std::size_t b) {
			    return fp::Svf::Settings{.cutoff = 0.01f * static_cast<f32>(1U << ((l + b) % 4)), .q = 2.f + static_cast<f32>(b),
			                             .mode = fp::Svf::Mode::BAND_PASS};
		    },
		    input(kBlock * 4));
	});
	it("decays from an impulse through the flush-to-zero range as the summed Monos", _ {
		const f32 one_pole = expect_sum_equals_monos<fp::OnePole, N>(self,
		    [](std::size_t l, std::size_t /*b*/) {
			    return fp::OnePole::Settings{.cutoff = 0.05f + (0.03f * static_cast<f32>(l))};
		    },
		    impulse(kBlock * 4));
		// The decay reached the range where a product of the state and a gain below 1 is subnormal.
		expect(one_pole).to_be_less_than(1e-37f);
		for (const auto mode : {fp::Svf::Mode::LOW_PASS, fp::Svf::Mode::BAND_PASS, fp::Svf::Mode::HIGH_PASS,
		                        fp::Svf::Mode::NOTCH}) {
			const f32 svf = expect_sum_equals_monos<fp::Svf, N>(self,
			    [mode](std::size_t l, std::size_t /*b*/) {
				    return fp::Svf::Settings{.cutoff = 0.05f + (0.02f * static_cast<f32>(l)),
				                             .q = 0.6f + (0.2f * static_cast<f32>(l)), .mode = mode};
			    },
			    impulse(kBlock * 8));
			expect(svf).to_be_less_than(1e-37f);
		}
	});
	it("sums Vca lanes, each with its own program and gain gated on, as scalar lanes at their split, summed", _ {
		fp::FlushToZero ftz;
		using VcaEnv = fp::Vca<fp::Envelope>;
		const auto in = input(kBlock * 4);
		Bank<VcaEnv, N, mix::Sum> bank;
		run_test::ScalarLanes<VcaEnv, N> mono;
		for (std::size_t l = 0; l < N; ++l) {
			const VcaEnv::Settings settings{
			    .envelope = {.program = fp::adsr(20.f + (7.f * static_cast<f32>(l)), 130.f, 0.5f, 140.f, {})},
			    .gain = 0.25f + (0.25f * static_cast<f32>(l))};
			bank.configure(l, settings);
			mono.configure(l, settings);
		}
		bool audible = false;
		for (std::size_t b = 0; b < 4; ++b) {
			const auto is = fp::Signal{in}.subspan(b * kBlock, kBlock);
			for (std::size_t l = 0; l < N; ++l) {
				if (b == 0 || b == 3) {
					bank.template on<&VcaEnv::gate_on>(l);
					mono.template on<&VcaEnv::gate_on>(l);
				}
				else if (b == 2 && l % 2 == 1) {
					bank.template on<&VcaEnv::gate_off>(l);
					mono.template on<&VcaEnv::gate_off>(l);
				}
			}
			std::array<std::vector<f32>, N> ref{};
			std::array<fp::Signal, N> lanes_in{};
			std::array<fp::Buffer, N> refs{};
			for (std::size_t l = 0; l < N; ++l) {
				ref[l].resize(kBlock);
				lanes_in[l] = is;
				refs[l] = fp::Buffer{ref[l]};
			}
			mono.render_block(lanes_in, refs);
			std::vector<f32> out(kBlock);
			bank.render_block(is, fp::Buffer{out});
			for (std::size_t i = 0; i < kBlock; ++i) {
				f32 expected = ref[0][i];
				for (std::size_t l = 1; l < N; ++l) {
					expected = expected + ref[l][i];
				}
				expect(std::bit_cast<uint32_t>(out[i])).to_equal(std::bit_cast<uint32_t>(expected));
				audible = audible || expected != 0.f;
			}
			for (std::size_t l = 0; l < N; ++l) {
				expect(same_bits(bank.state(l), mono.state(l))).to_be_true();
			}
		}
		expect(audible).to_be_true();
	});
	it("splits a block at the least run of its lanes, as the lanes stepped at that split and summed", _ {
		using run_test::AddPeriodic;
		const std::array<f32, 4> periods{7.f, 5.f, 33.f, 4.f};
		Bank<AddPeriodic, N, mix::Sum> bank;
		std::array<AddPeriodic::Coefficients, N> c{};
		std::array<AddPeriodic::State, N> s{};
		for (std::size_t l = 0; l < N; ++l) {
			bank.configure(l, {.period = periods[l]});
			bank.template on<&AddPeriodic::start>(l);
			c[l] = AddPeriodic::coefficients({.period = periods[l]});
			AddPeriodic::start(c[l], s[l]);
		}
		std::vector<f32> in(57, 0.25f);
		std::vector<f32> out(57);
		bank.render_block(fp::Signal{in}, fp::Buffer{out});
		std::vector<f32> want;
		for (std::size_t i = 0; i < in.size();) {
			std::size_t m = in.size() - i;
			for (std::size_t l = 0; l < N; ++l) {
				m = std::min(m, AddPeriodic::run_length(c[l], s[l], in.size() - i));
			}
			for (std::size_t l = 0; l < N; ++l) {
				AddPeriodic::prepare_run(c[l], s[l], m);
			}
			for (std::size_t t = 0; t < m; ++t) {
				f32 total = 0.f;
				for (std::size_t l = 0; l < N; ++l) {
					total += AddPeriodic::step(c[l], EmptyBlock{}, s[l], in[i + t]);
				}
				want.push_back(total);
			}
			i += m;
		}
		expect(out).to_equal(want);
	});
	it("reads back each lane's state, and resets one lane alone", _ {
		fp::FlushToZero ftz;
		const auto in = input();
		Bank<fp::Svf, N, mix::Sum> bank;
		std::array<Mono<fp::Svf>, N> mono{};
		std::vector<f32> out(in.size()), sink(in.size());
		for (std::size_t l = 0; l < N; ++l) {
			bank.configure(l, band(l));
			mono[l].configure(band(l));
			mono[l].render_block(fp::Signal{in}, fp::Buffer{sink});
		}
		bank.render_block(fp::Signal{in}, fp::Buffer{out});
		for (std::size_t l = 0; l < N; ++l) {
			expect(same_bits(bank.state(l), mono[l].state())).to_be_true();
		}
		expect(same_bits(bank.state(1), fp::Svf::State{})).to_be_false();
		bank.reset(1);
		mono[1].reset();
		for (std::size_t l = 0; l < N; ++l) {
			expect(same_bits(bank.state(l), mono[l].state())).to_be_true();
		}
		expect(same_bits(bank.state(1), fp::Svf::State{})).to_be_true();
	});
	// clang-format on
}

} // namespace

// clang-format off
// One signal into the copies, their mix out: a block processor.
static_assert(block_processor<Bank<fp::Svf, 4, mix::Sum>>);
static_assert(block_processor<Bank<fp::Svf, 4, mix::Weighted>>);

describe bank_spec_body("Bank<K, N, Mix>", ${
	context("at N = 2", _ { bank_specs<2>(self); });
	context("at N = 4", _ { bank_specs<4>(self); });
});
// clang-format on

DELUGE_SPEC(bank_spec, bank_spec_body)
