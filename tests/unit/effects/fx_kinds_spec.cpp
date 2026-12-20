// The slot kinds: each renders what its kernel renders run directly with the same settings, glides a changed param
// across the next block, mixes dry and wet at equal power (0 the input exactly), and the kind list makes each by id.

#include "dsp/float/delay/delay_line.h"
#include "effects/kinds/kind_support.h"
#include "effects/kinds/kinds.h"
#include "effects/kinds/ladder.h"
#include "effects/kinds/modal.h"
#include "effects/kinds/string.h"
#include "effects/kinds/svf.h"

#include "dsp/float/filter/ladder.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/modal_resonator.h"
#include "dsp/float/physical/string.h"
#include "dsp/float/physical/voicing.h"
#include "plugin/clap/effect_host.h"
#include "plugin/clap/hosted.h"

#include "../plugin/effect_fixtures.h"
#include "plugin/effect.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/types/param.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.drivers;

namespace {

namespace plugin = deluge::plugin;
namespace dsp = deluge::dsp;
namespace kinds = deluge::effects::kinds;
using Svf = kinds::SvfFx<spec_fx::Host>;
using Ladder = kinds::LadderFx<spec_fx::Host>;

static_assert(plugin::effect<Svf, spec_fx::Host>);
static_assert(plugin::effect<Ladder, spec_fx::Host>);
using StringFx = kinds::StringFx<spec_fx::Host>;
using ModalFx = kinds::ModalFx<spec_fx::Host>;
static_assert(plugin::effect<StringFx, spec_fx::Host>);
static_assert(plugin::effect<ModalFx, spec_fx::Host>);
namespace voicing = dsp::fp::voicing;
using StringKernel = dsp::fp::String<dsp::fp::delay::Layout::CONTIGUOUS>;

constexpr float kRate = 48000.f;
constexpr uint32_t kBlock = 64;
constexpr plugin::Activate kActivate{.sample_rate = kRate, .max_block = kBlock};

/// A deterministic noise block, left and right different.
struct Noise {
	uint32_t x = 12345;
	float next() {
		x = (x * 1664525U) + 1013904223U;
		return (static_cast<float>(x >> 8U) / 16777216.f) - 0.5f;
	}
	void fill(std::vector<float>& left, std::vector<float>& right) {
		for (std::size_t i = 0; i < left.size(); ++i) {
			left[i] = next();
			right[i] = 0.7f * next();
		}
	}
};

using Params = std::vector<std::pair<plugin::ParamId, float>>;

[[nodiscard]] std::vector<plugin::Event> events_of(const Params& params) {
	std::vector<plugin::Event> out;
	for (const auto& [id, value] : params) {
		out.push_back({.offset = 0, .body = plugin::ParamValue{.id = id, .value = value}});
	}
	return out;
}

/// Runs @p fx over @p blocks noise blocks, @p params on the first and @p change on block @p at; returns both channels.
template <class Fx>
std::array<std::vector<float>, 2> render(Fx& fx, std::size_t blocks, const Params& params, const Params& change = {},
                                         std::size_t at = 1) {
	Noise noise;
	std::array<std::vector<float>, 2> out;
	for (std::size_t b = 0; b < blocks; ++b) {
		std::vector<float> l(kBlock), r(kBlock);
		noise.fill(l, r);
		const std::vector<plugin::Event> events = events_of(b == 0 ? params : (b == at ? change : Params{}));
		plugin::EffectBlock block{.frames = kBlock, .events = events, .transport = {}, .left = l, .right = r};
		std::ignore = fx.process(block);
		out[0].insert(out[0].end(), l.begin(), l.end());
		out[1].insert(out[1].end(), r.begin(), r.end());
	}
	return out;
}

/// The noise both channels of render() feed.
[[nodiscard]] std::array<std::vector<float>, 2> input(std::size_t blocks) {
	Noise noise;
	std::array<std::vector<float>, 2> out{std::vector<float>(blocks * kBlock), std::vector<float>(blocks * kBlock)};
	for (std::size_t b = 0; b < blocks; ++b) {
		std::vector<float> l(kBlock), r(kBlock);
		noise.fill(l, r);
		std::ranges::copy(l, out[0].begin() + static_cast<std::ptrdiff_t>(b * kBlock));
		std::ranges::copy(r, out[1].begin() + static_cast<std::ptrdiff_t>(b * kBlock));
	}
	return out;
}

template <class Fx>
struct Running {
	spec_fx::Host host;
	Fx fx;
	Running() {
		std::ignore = fx.activate(kActivate, host);
		fx.start_processing();
	}
	Running(const Running&) = delete;
	Running& operator=(const Running&) = delete;
	Running(Running&&) = delete;
	Running& operator=(Running&&) = delete;
	~Running() { fx.deactivate(); }
};

[[nodiscard]] bool bitwise_equal(const std::vector<float>& a, const std::vector<float>& b) {
	return std::ranges::equal(
	    a, b, [](float x, float y) { return std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(y); });
}

[[nodiscard]] float peak(const std::vector<float>& v, std::size_t from, std::size_t to) {
	float p = 0.f;
	for (std::size_t i = from; i < to; ++i) {
		p = std::max(p, std::abs(v[i]));
	}
	return p;
}

/// The worst difference from a per-sample-recomputed reference over the block after a change, as a fraction of the
/// reference's peak there, and the block-edge steps of both.
struct Glide {
	float peak = 0.f; ///< The reference's, over the block after the change: the comparison means nothing at 0.
	float worst = 0.f;
	float edge = 0.f;
	float reference_edge = 0.f;
};
[[nodiscard]] Glide compare_glide(const std::vector<float>& got, const std::vector<float>& reference) {
	Glide g;
	const float p = peak(reference, kBlock, 2 * kBlock);
	g.peak = p;
	for (std::size_t i = kBlock; i < 2 * kBlock; ++i) {
		g.worst = std::max(g.worst, std::abs(got[i] - reference[i]) / p);
	}
	g.edge = std::abs(got[kBlock] - got[kBlock - 1]);
	g.reference_edge = std::abs(reference[kBlock] - reference[kBlock - 1]);
	return g;
}

/// A string the spec drives by hand: Mono<fp::String> over lines it owns, voiced as StringFx voices it.
struct HandString {
	std::vector<float> lines = std::vector<float>(
	    dsp::fp::delay::storage_size<dsp::fp::delay::Layout::CONTIGUOUS, float>(StringFx::line_length(kRate))
	    + dsp::fp::delay::storage_size<dsp::fp::delay::Layout::CONTIGUOUS, float>(StringFx::kStretchLength));
	dsp::Mono<StringKernel> mono;
	HandString() {
		voicing::build_tables();
		mono.set_memory({.string = {.data = lines.data(), .length = StringFx::line_length(kRate)},
		                 .stretch = {.data = lines.data()
		                                     + dsp::fp::delay::storage_size<dsp::fp::delay::Layout::CONTIGUOUS, float>(
		                                         StringFx::line_length(kRate)),
		                             .length = StringFx::kStretchLength}});
	}
	float brightness = 0.5f;
	float damping = 0.5f;
	void voice(float pitch) {
		StringKernel::Settings s{};
		s.line_length = static_cast<float>(StringFx::line_length(kRate));
		voicing::string_voicing({.sample_rate = kRate,
		                         .frequency_hz = kinds::pitch_hz(pitch),
		                         .structure = 0.25f,
		                         .brightness = brightness,
		                         .damping = damping,
		                         .position = 0.5f},
		                        s);
		mono.configure(s);
	}
	/// One run of the excitation (the mono sum of @p l and @p r) into @p l (out) and @p r (aux).
	void run(std::span<float> l, std::span<float> r) {
		std::vector<float> excitation(l.size()), noise(l.size(), 0.f);
		for (std::size_t i = 0; i < l.size(); ++i) {
			excitation[i] = (l[i] + r[i]) * 0.5f;
		}
		mono.render_block(excitation, noise, l, r);
	}
};

/// A modal resonator the spec drives by hand: fp::ModalResonator, voiced as ModalFx voices it.
struct HandModal {
	dsp::fp::ModalResonator resonator;
	HandModal() { voicing::build_tables(); }
	float brightness = 0.5f;
	float damping = 0.5f;
	void voice(float pitch, dsp::fp::TermChange change = dsp::fp::TermChange::JUMP) {
		dsp::fp::ModalBank<64>::Settings s{};
		voicing::modal_voicing<64>({.sample_rate = kRate,
		                            .frequency_hz = kinds::pitch_hz(pitch),
		                            .structure = 0.25f,
		                            .brightness = brightness,
		                            .damping = damping,
		                            .position = 0.5f,
		                            .spread = 1.f,
		                            .resolution = 64},
		                           s);
		std::array<dsp::fp::ModalBank<16>::Settings, 4> lanes{};
		voicing::deinterleave_modes<16>(s, lanes);
		resonator.configure(lanes, change);
	}
	void run(std::span<float> l, std::span<float> r) {
		std::vector<float> in(l.size());
		for (std::size_t i = 0; i < l.size(); ++i) {
			in[i] = (l[i] + r[i]) * 0.5f;
		}
		resonator.render_block(in, l, r);
	}
};

/// Renders @p hand over render()'s noise at pitch 50, damping 0.5: from block @p at, a glide to @p pitch and
/// @p damping, voiced once at the target and its terms ramped across the block.
std::array<std::vector<float>, 2> modal_glide_by_hand(HandModal& hand, std::size_t blocks, std::size_t at, float pitch,
                                                      float damping) {
	const auto in = input(blocks);
	std::array<std::vector<float>, 2> out{in[0], in[1]};
	hand.voice(50.f);
	for (std::size_t b = 0; b < blocks; ++b) {
		if (b == at) {
			hand.damping = damping;
			hand.voice(pitch, dsp::fp::TermChange::GLIDE);
		}
		hand.run(std::span<float>{out[0]}.subspan(b * kBlock, kBlock),
		         std::span<float>{out[1]}.subspan(b * kBlock, kBlock));
	}
	return out;
}

/// Renders @p hand over render()'s noise: blocks at @p pitch, then from block @p at a glide to @p to in 16-sample runs.
template <class Hand>
std::array<std::vector<float>, 2> by_hand(Hand& hand, std::size_t blocks, float pitch, float to, std::size_t at) {
	const auto in = input(blocks);
	std::array<std::vector<float>, 2> out{in[0], in[1]};
	hand.voice(pitch);
	for (std::size_t b = 0; b < blocks; ++b) {
		if (b != at) {
			hand.run(std::span<float>{out[0]}.subspan(b * kBlock, kBlock),
			         std::span<float>{out[1]}.subspan(b * kBlock, kBlock));
			continue;
		}
		constexpr std::size_t kRun = kinds::kGlideRun;
		for (std::size_t r = 0; r < kBlock / kRun; ++r) {
			hand.voice(pitch + ((to - pitch) * static_cast<float>(r + 1) / static_cast<float>(kBlock / kRun)));
			hand.run(std::span<float>{out[0]}.subspan((b * kBlock) + (r * kRun), kRun),
			         std::span<float>{out[1]}.subspan((b * kBlock) + (r * kRun), kRun));
		}
	}
	return out;
}

/// Renders @p hand over render()'s noise at pitch 50: blocks with its knob @p knob at @p from, then from block @p at a
/// glide to @p to in 16-sample runs.
template <class Hand>
std::array<std::vector<float>, 2> knob_by_hand(Hand& hand, std::size_t blocks, float Hand::* knob, float from, float to,
                                               std::size_t at) {
	const auto in = input(blocks);
	std::array<std::vector<float>, 2> out{in[0], in[1]};
	hand.*knob = from;
	hand.voice(50.f);
	for (std::size_t b = 0; b < blocks; ++b) {
		if (b != at) {
			hand.run(std::span<float>{out[0]}.subspan(b * kBlock, kBlock),
			         std::span<float>{out[1]}.subspan(b * kBlock, kBlock));
			continue;
		}
		constexpr std::size_t kRun = kinds::kGlideRun;
		for (std::size_t r = 0; r < kBlock / kRun; ++r) {
			hand.*knob = from + ((to - from) * static_cast<float>(r + 1) / static_cast<float>(kBlock / kRun));
			hand.voice(50.f);
			hand.run(std::span<float>{out[0]}.subspan((b * kBlock) + (r * kRun), kRun),
			         std::span<float>{out[1]}.subspan((b * kBlock) + (r * kRun), kRun));
		}
	}
	return out;
}

/// Plucks @p fx with one loud block, then counts the blocks it reports Tail before Sleep.
template <class Fx>
std::pair<int, plugin::Status> ring_out(Fx& fx, const Params& params) {
	std::vector<float> l(kBlock, 0.f), r(kBlock, 0.f);
	l[0] = 1.f;
	r[0] = 1.f;
	const std::vector<plugin::Event> events = events_of(params);
	plugin::EffectBlock pluck{.frames = kBlock, .events = events, .transport = {}, .left = l, .right = r};
	std::ignore = fx.process(pluck);
	int tails = 0;
	plugin::Status status = plugin::Status::Tail;
	while (status == plugin::Status::Tail && tails < 200000) {
		std::ranges::fill(l, 0.f);
		std::ranges::fill(r, 0.f);
		plugin::EffectBlock quiet{.frames = kBlock, .events = {}, .transport = {}, .left = l, .right = r};
		status = fx.process(quiet);
		tails += status == plugin::Status::Tail ? 1 : 0;
	}
	return {tails, status};
}

} // namespace

// clang-format off
describe fx_kinds("the slot kinds", ${
	it("SVF at fixed params renders what Mono<fp::Svf> renders, each channel", _ {
		for (uint8_t mode = 0; mode < 4; ++mode) {
			Running<Svf> fx;
			const auto got = render(fx.fx, 4, {{Svf::kMode, static_cast<float>(mode)}, {Svf::kCutoff, 1200.f}, {Svf::kQ, 2.f}});
			const auto in = input(4);
			for (std::size_t ch = 0; ch < 2; ++ch) {
				dsp::Mono<dsp::fp::Svf> reference{{.cutoff = 1200.f / kRate, .q = 2.f, .mode = static_cast<dsp::fp::Svf::Mode>(mode)}};
				std::vector<float> want(in[ch].size());
				for (std::size_t b = 0; b < 4; ++b) {
					reference.render_block(std::span<const float>{in[ch]}.subspan(b * kBlock, kBlock), std::span<float>{want}.subspan(b * kBlock, kBlock));
				}
				expect(bitwise_equal(got[ch], want)).to_be_true();
			}
		}
	});

	it("SVF glides a cutoff change across the next block", _ {
		Running<Svf> fx;
		const auto got = render(fx.fx, 2, {{Svf::kCutoff, 1000.f}, {Svf::kQ, 2.f}}, {{Svf::kCutoff, 1200.f}});
		const auto in = input(2);
		dsp::fp::Svf::State s{};
		std::vector<float> want(2 * kBlock);
		for (std::size_t i = 0; i < 2 * kBlock; ++i) {
			const float t = i < kBlock ? 0.f : static_cast<float>(i - kBlock) / static_cast<float>(kBlock);
			const float hz = 1000.f + (200.f * t);
			const auto c = dsp::fp::Svf::coefficients({.cutoff = hz / kRate, .q = 2.f, .mode = dsp::fp::Svf::Mode::LOW_PASS});
			want[i] = dsp::fp::Svf::step<dsp::fp::Svf::Mode::LOW_PASS, float>(c, {}, s, in[0][i]);
		}
		const Glide g = compare_glide(got[0], want);
		expect(g.worst).to_be_less_than(2e-3f);
		expect(g.edge).to_be_less_than(g.reference_edge + 1e-3f);
	});

	it("SVF crossfades a mode change over the next block", _ {
		Running<Svf> fx;
		const auto got = render(fx.fx, 2, {{Svf::kCutoff, 1000.f}, {Svf::kQ, 2.f}}, {{Svf::kMode, 2.f}});
		const auto in = input(2);
		dsp::fp::Svf::State s{};
		const auto c = dsp::fp::Svf::coefficients({.cutoff = 1000.f / kRate, .q = 2.f, .mode = dsp::fp::Svf::Mode::LOW_PASS});
		for (std::size_t i = 0; i < 2 * kBlock; ++i) {
			float v2 = 0.f;
			const float v1 = dsp::fp::svf_tick(c.a1, c.a2, c.a3, s.ic1, s.ic2, in[0][i], v2);
			const float high = (in[0][i] - (c.k * v1)) - v2;
			const float t = i < kBlock ? 0.f : static_cast<float>(i - kBlock + 1) / static_cast<float>(kBlock);
			expect(got[0][i]).to_be_within(1e-5f).of(v2 + ((high - v2) * t));
		}
	});

	it("the ladder at fixed params renders what Mono<fp::Ladder> renders, each channel, in either flavour", _ {
		for (uint8_t flavour = 0; flavour < 2; ++flavour) {
			Running<Ladder> fx;
			const auto got = render(fx.fx, 4, {{Ladder::kMode, static_cast<float>(flavour)}, {Ladder::kResponse, 1.f}, {Ladder::kCutoff, 1500.f},
			                                   {Ladder::kResonance, 2.f}, {Ladder::kDrive, 2.f}});
			const auto in = input(4);
			for (std::size_t ch = 0; ch < 2; ++ch) {
				dsp::Mono<dsp::fp::Ladder> reference{{.cutoff = 1500.f / kRate, .resonance = 2.f, .drive = 2.f,
				                                      .response = dsp::fp::Ladder::Response::LP12, .morph_to = dsp::fp::Ladder::Response::LP12,
				                                      .mode = static_cast<dsp::fp::Ladder::Mode>(flavour)}};
				std::vector<float> want(in[ch].size());
				for (std::size_t b = 0; b < 4; ++b) {
					reference.render_block(std::span<const float>{in[ch]}.subspan(b * kBlock, kBlock), std::span<float>{want}.subspan(b * kBlock, kBlock));
				}
				expect(bitwise_equal(got[ch], want)).to_be_true();
			}
		}
	});

	it("the ladder glides a cutoff change across the next block", _ {
		Running<Ladder> fx;
		const auto got = render(fx.fx, 2, {{Ladder::kCutoff, 1000.f}, {Ladder::kResonance, 2.f}}, {{Ladder::kCutoff, 1200.f}});
		const auto in = input(2);
		dsp::fp::Ladder::State s{};
		std::vector<float> want(2 * kBlock);
		for (std::size_t i = 0; i < 2 * kBlock; ++i) {
			const float t = i < kBlock ? 0.f : static_cast<float>(i - kBlock) / static_cast<float>(kBlock);
			const auto c = dsp::fp::Ladder::coefficients({.cutoff = (1000.f + (200.f * t)) / kRate, .resonance = 2.f});
			want[i] = dsp::fp::Ladder::step<dsp::fp::Ladder::Mode::CLEAN, float>(c, {}, s, in[0][i]);
		}
		const Glide g = compare_glide(got[0], want);
		expect(g.worst).to_be_less_than(2e-3f);
		expect(g.edge).to_be_less_than(g.reference_edge + 1e-3f);
	});

	it("mixes dry and wet at equal power: 0 the input exactly, 1 the filter, 0.5 between", _ {
		const auto in = input(3);
		Running<Svf> wet;
		const auto filtered = render(wet.fx, 3, {{Svf::kCutoff, 800.f}});
		Running<Svf> dry;
		const auto passed = render(dry.fx, 3, {{Svf::kCutoff, 800.f}, {plugin::kDryWetParam, 0.f}});
		expect(bitwise_equal(passed[0], in[0])).to_be_true();
		expect(bitwise_equal(passed[1], in[1])).to_be_true();
		Running<Svf> half;
		const auto mixed = render(half.fx, 3, {{Svf::kCutoff, 800.f}, {plugin::kDryWetParam, 0.5f}});
		const float g = std::sqrt(0.5f);
		for (std::size_t i = 0; i < in[0].size(); ++i) {
			expect(mixed[0][i]).to_be_within(1e-6f).of((in[0][i] * g) + (filtered[0][i] * g));
		}
		Running<Ladder> ladder_dry;
		const auto ladder_passed = render(ladder_dry.fx, 3, {{plugin::kDryWetParam, 0.f}});
		expect(bitwise_equal(ladder_passed[1], in[1])).to_be_true();
	});

	it("settles to exact silence when its tail has decayed: no subnormal output, Sleep", _ {
		auto settles = [&]<class Fx>(Fx& fx, const Params& params) {
			std::vector<float> l(kBlock, 0.5f), r(kBlock, -0.5f);
			const std::vector<plugin::Event> events = events_of(params);
			plugin::EffectBlock loud{.frames = kBlock, .events = events, .transport = {}, .left = l, .right = r};
			std::ignore = fx.process(loud);
			plugin::Status status = plugin::Status::Tail;
			bool subnormal = false;
			for (int b = 0; b < 20000 && status != plugin::Status::Sleep; ++b) {
				std::ranges::fill(l, 0.f);
				std::ranges::fill(r, 0.f);
				plugin::EffectBlock quiet{.frames = kBlock, .events = {}, .transport = {}, .left = l, .right = r};
				status = fx.process(quiet);
				subnormal = subnormal || std::ranges::any_of(l, [](float s) { return s != 0.f && !std::isnormal(s); });
			}
			expect(status).to_equal(plugin::Status::Sleep);
			expect(subnormal).to_be_false();
			expect(std::ranges::all_of(l, [](float s) { return s == 0.f; })).to_be_true();
		};
		Running<Svf> svf;
		settles(svf.fx, {{Svf::kCutoff, 300.f}, {Svf::kQ, 10.f}});
		Running<Ladder> ladder;
		settles(ladder.fx, {{Ladder::kCutoff, 300.f}, {Ladder::kResonance, 3.5f}});
	});

	it("the string at fixed params renders what Mono<fp::String> with string_voicing renders", _ {
		Running<StringFx> fx;
		const auto got = render(fx.fx, 6, {{StringFx::kPitch, 50.f}});
		HandString hand;
		const auto want = by_hand(hand, 6, 50.f, 50.f, 99);
		expect(bitwise_equal(got[0], want[0])).to_be_true();
		expect(bitwise_equal(got[1], want[1])).to_be_true();
	});

	it("the modal bank at fixed params renders what fp::ModalResonator voiced by modal_voicing renders", _ {
		Running<ModalFx> fx;
		const auto got = render(fx.fx, 6, {{ModalFx::kPitch, 50.f}});
		HandModal hand;
		const auto want = by_hand(hand, 6, 50.f, 50.f, 99);
		expect(bitwise_equal(got[0], want[0])).to_be_true();
		expect(bitwise_equal(got[1], want[1])).to_be_true();
	});

	it("glides a pitch change across the next block: the string in 16-sample runs, the modal bank by its ramped terms", _ {
		Running<StringFx> string;
		const auto got = render(string.fx, 3, {{StringFx::kPitch, 50.f}}, {{StringFx::kPitch, 57.f}}, 1);
		HandString hand_string;
		const auto want = by_hand(hand_string, 3, 50.f, 57.f, 1);
		const Glide g = compare_glide(got[0], want[0]);
		expect(g.worst).to_be_less_than(1e-6f);
		expect(g.edge).to_be_less_than(g.reference_edge + 1e-3f);
		Running<ModalFx> modal;
		const auto got_modal = render(modal.fx, 3, {{ModalFx::kPitch, 50.f}}, {{ModalFx::kPitch, 57.f}}, 1);
		HandModal hand_modal;
		const auto want_modal = modal_glide_by_hand(hand_modal, 3, 1, 57.f, 0.5f);
		const Glide gm = compare_glide(got_modal[0], want_modal[0]);
		expect(g.peak).to_be_greater_than(1e-3f);
		expect(gm.peak).to_be_greater_than(1e-3f);
		expect(gm.worst).to_be_less_than(1e-6f);
		expect(gm.edge).to_be_less_than(gm.reference_edge + 1e-3f);
	});

	it("glides a knob change across the next block: the string in 16-sample runs, the modal bank by its ramped terms", _ {
		Running<StringFx> string;
		const auto got = render(string.fx, 3, {{StringFx::kPitch, 50.f}}, {{StringFx::kBrightness, 0.9f}}, 1);
		HandString hand_string;
		const auto want = knob_by_hand(hand_string, 3, &HandString::brightness, 0.5f, 0.9f, 1);
		const Glide g = compare_glide(got[0], want[0]);
		expect(g.peak).to_be_greater_than(1e-3f);
		expect(g.worst).to_be_less_than(1e-6f);
		Running<ModalFx> modal;
		const auto got_modal = render(modal.fx, 3, {{ModalFx::kPitch, 50.f}}, {{ModalFx::kDamping, 0.9f}}, 1);
		HandModal hand_modal;
		const auto want_modal = modal_glide_by_hand(hand_modal, 3, 1, 50.f, 0.9f);
		const Glide gm = compare_glide(got_modal[0], want_modal[0]);
		expect(gm.peak).to_be_greater_than(1e-3f);
		expect(gm.worst).to_be_less_than(1e-6f);
		expect(gm.edge).to_be_less_than(gm.reference_edge + 1e-3f);
	});

	it("takes the modal bank's terms at once on its first block after it sleeps, a knob changed meanwhile", _ {
		Running<ModalFx> fx;
		const auto [tails, end] = ring_out(fx.fx, {{ModalFx::kDamping, 0.2f}});
		expect(end).to_equal(plugin::Status::Sleep);
		std::ignore = tails;
		const auto in = input(1);
		std::vector<float> l = in[0], r = in[1];
		const std::vector<plugin::Event> change = events_of({{ModalFx::kDamping, 0.8f}});
		plugin::EffectBlock block{.frames = kBlock, .events = change, .transport = {}, .left = l, .right = r};
		std::ignore = fx.fx.process(block);
		HandModal hand;
		hand.damping = 0.8f;
		hand.voice(57.f);
		std::vector<float> hl = in[0], hr = in[1];
		hand.run(hl, hr);
		expect(bitwise_equal(l, hl)).to_be_true();
	});

	it("glides the modal bank across a host block longer than its resonator's, piece by piece", _ {
		spec_fx::Host host;
		ModalFx fx;
		std::ignore = fx.activate({.sample_rate = kRate, .max_block = 256}, host);
		Noise noise;
		std::vector<float> l0(256), r0(256), l1(256), r1(256);
		noise.fill(l0, r0);
		noise.fill(l1, r1);
		const std::vector<float> in_l1 = l1, in_r1 = r1;
		const std::vector<float> in_l0 = l0, in_r0 = r0;
		const std::vector<plugin::Event> first = events_of({{ModalFx::kPitch, 50.f}});
		plugin::EffectBlock b0{.frames = 256, .events = first, .transport = {}, .left = l0, .right = r0};
		std::ignore = fx.process(b0);
		const std::vector<plugin::Event> up = events_of({{ModalFx::kPitch, 57.f}});
		plugin::EffectBlock b1{.frames = 256, .events = up, .transport = {}, .left = l1, .right = r1};
		std::ignore = fx.process(b1);
		HandModal hand;
		std::vector<float> hl0 = in_l0, hr0 = in_r0, hl1 = in_l1, hr1 = in_r1;
		hand.voice(50.f);
		hand.run(std::span<float>{hl0}.first(128), std::span<float>{hr0}.first(128));
		hand.run(std::span<float>{hl0}.subspan(128), std::span<float>{hr0}.subspan(128));
		hand.voice(53.5f, dsp::fp::TermChange::GLIDE); // each piece glides to the knobs at its end
		hand.run(std::span<float>{hl1}.first(128), std::span<float>{hr1}.first(128));
		hand.voice(57.f, dsp::fp::TermChange::GLIDE);
		hand.run(std::span<float>{hl1}.subspan(128), std::span<float>{hr1}.subspan(128));
		expect(bitwise_equal(l1, hl1)).to_be_true();
		fx.deactivate();
	});

	it("ignores a param value that is not a number", _ {
		Running<Svf> fx;
		std::ignore = render(fx.fx, 1, {{Svf::kCutoff, std::numeric_limits<float>::quiet_NaN()}});
		expect(fx.fx.value(Svf::kCutoff)).to_equal(2000.f);
	});

	it("rings on after a pluck stops (Tail), then sleeps, string and modal", _ {
		Running<StringFx> string;
		const auto [string_tails, string_end] = ring_out(string.fx, {{StringFx::kDamping, 0.2f}});
		expect(string_tails).to_be_greater_than(10);
		expect(string_end).to_equal(plugin::Status::Sleep);
		Running<ModalFx> modal;
		const auto [modal_tails, modal_end] = ring_out(modal.fx, {{ModalFx::kDamping, 0.2f}});
		expect(modal_tails).to_be_greater_than(10);
		expect(modal_end).to_equal(plugin::Status::Sleep);
	});

	it("takes the string's lines from the host, LARGE, and frees them", _ {
		spec_fx::Host host;
		{
			StringFx fx;
			expect(fx.activate(kActivate, host)).to_be_true();
			std::size_t large = 0;
			for (const auto& [p, a] : host.live) {
				large += a.second == plugin::Placement::Large ? a.first : 0;
			}
			expect(large + 1).to_be_greater_than(dsp::fp::delay::storage_size<dsp::fp::delay::Layout::CONTIGUOUS, float>(StringFx::line_length(kRate)) * sizeof(float));
			fx.deactivate();
		}
		expect(host.live.empty()).to_be_true();
		spec_fx::Host refusing;
		refusing.refuse_large = true;
		StringFx fx;
		expect(fx.activate(kActivate, refusing)).to_be_false();
		expect(refusing.live.empty()).to_be_true();
	});

	it("takes a params flush (a block of 0 frames) as values only: it renders nothing and the next block glides", _ {
		Running<Svf> fx;
		const auto in = input(2);
		std::vector<float> l(in[0].begin(), in[0].begin() + kBlock), r(in[1].begin(), in[1].begin() + kBlock);
		const std::vector<plugin::Event> first = events_of({{Svf::kCutoff, 1000.f}, {Svf::kQ, 2.f}});
		plugin::EffectBlock b0{.frames = kBlock, .events = first, .transport = {}, .left = l, .right = r};
		std::ignore = fx.fx.process(b0);
		const std::vector<plugin::Event> change = events_of({{Svf::kCutoff, 1200.f}});
		plugin::EffectBlock flush{.frames = 0, .events = change, .transport = {}, .left = {}, .right = {}};
		std::ignore = fx.fx.process(flush);
		expect(fx.fx.value(Svf::kCutoff)).to_equal(1200.f);
		std::vector<float> l1(in[0].begin() + kBlock, in[0].end()), r1(in[1].begin() + kBlock, in[1].end());
		plugin::EffectBlock b1{.frames = kBlock, .events = {}, .transport = {}, .left = l1, .right = r1};
		std::ignore = fx.fx.process(b1);
		Running<Svf> reference;
		const auto want = render(reference.fx, 2, {{Svf::kCutoff, 1000.f}, {Svf::kQ, 2.f}}, {{Svf::kCutoff, 1200.f}});
		std::vector<float> got = l;
		got.insert(got.end(), l1.begin(), l1.end());
		expect(bitwise_equal(got, want[0])).to_be_true();
		StringFx unactivated;
		std::ignore = unactivated.process(flush);
		const std::vector<plugin::Event> pitch = events_of({{StringFx::kPitch, 60.f}});
		plugin::EffectBlock string_flush{.frames = 0, .events = pitch, .transport = {}, .left = {}, .right = {}};
		std::ignore = unactivated.process(string_flush);
		expect(unactivated.value(StringFx::kPitch)).to_equal(60.f);
	});

	it("makes each kind in its list by id, each a CLAP effect with that id", _ {
		spec_fx::Host host;
		deluge::plugin::clap::EffectHost<spec_fx::Host> effect_host{host};
		expect(kinds::kKindIds.size()).to_be_greater_than(std::size_t{1});
		for (const std::string_view id : kinds::kKindIds) {
			std::optional<deluge::plugin::clap::Hosted> fx = deluge::plugin::clap::Hosted::adopt(kinds::create_kind(effect_host.host(), id));
			expect(fx.has_value()).to_be_true();
			expect(std::string{fx->plugin()->desc->id}).to_equal(std::string{id});
			expect(fx->activate(kRate, 1, kBlock)).to_be_true();
			expect(fx->cost_per_sample()).to_be_greater_than(0U);
		}
		expect(kinds::create_kind(effect_host.host(), "deluge.fx.nope")).to_be_null();
	});
});
// clang-format on

CPPSPEC_SPEC(fx_kinds)
