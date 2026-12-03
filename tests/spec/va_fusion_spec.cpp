#include "dsp/fixed/osc/analog/part.h"
#include "dsp/fixed/osc/analog/rows.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <span>
#include <vector>

// The virtual analog engine renders a warper inside its target's own pass where it can (fused: FM's sine straight into
// its carrier's phase, sync's restarts in the slave's), rather than rendering it ahead and storing what it does. These
// check the fused paths against the ones they stand in for, block by block, including blocks that move between the
// two mid-note.

namespace {

namespace analog = deluge::dsp::fixed::analog;
using analog::BlockParams;
using analog::Model;
using analog::OscillatorSetup;
using analog::Target;
using analog::UnitState;
using analog::WarperSetup;
using analog::WarpType;

/// What each scenario changes from the base: two sine carriers, each FM'd by a warper of its own
struct Scenario {
	Model model = Model::SINE;     ///< Both oscillators'
	bool feedback_toggles = false; ///< Oscillator 1's feedback (its shape) up in some blocks
	bool shared_target = false;    ///< Warper 2 on oscillator 1 in some blocks (fusion off then)
	bool warper_feedback = false;  ///< Warper 1's feedback (its shape) up in some blocks
	bool sync = false;             ///< Warper 1 syncs oscillator 1 (band limited), its pitch swept
	bool ring = false;             ///< Warper 1 ring modulates oscillator 1
	bool band_limited = false;     ///< Both oscillators band limited
	bool light = false;            ///< Shallow FM: a tight bound, so band limiting fused jumps far between crossings
	bool shaped = false;           ///< The oscillators' timbre, colour and shape up (not their plain cores)
};

/// 400 blocks of random lengths, the output of every one, with fusion on or off
std::vector<int32_t> render(const Scenario& scenario, bool fuse) {
	analog::testing::fuse_warpers = fuse;
	static analog::Scratch scratch;
	UnitState osc1 = UnitState::starting_at(0);
	UnitState osc2 = UnitState::starting_at(0x12345678);
	UnitState warp1 = UnitState::starting_at(0x40000000);
	UnitState warp2 = UnitState::starting_at(7);
	std::vector<int32_t> out;
	std::vector<int32_t> block(analog::kMaxBlock + 4);
	uint32_t random = 1;
	for (int b = 0; b < 400; b++) {
		random = (random * 1664525u) + 1013904223u;
		const int n = 16 + static_cast<int>((random >> 8) % 100);
		const float t = static_cast<float>(b) / 400.f;
		auto ramp = [](float start, float end) { return BlockParams::Ramp{.start = start, .end = end}; };
		const BlockParams flat{.timbre = ramp(0, 0), .colour = ramp(0, 0), .shape = ramp(0, 0)};
		OscillatorSetup setup1{
		    .model = scenario.model,
		    .increment = 0x01000000u + (static_cast<uint32_t>(b) * 1000u),
		    .params = flat,
		    .gain = ramp((0.3f + 0.1f * t) * 0x1p30f, (0.3f + 0.1f * (t + 0.0025f)) * 0x1p30f),
		    .band_limit = scenario.band_limited,
		    .state = &osc1,
		};
		OscillatorSetup setup2 = setup1;
		setup2.increment = 0x01800000u;
		setup2.gain = ramp(0.2f * 0x1p30f, 0.25f * 0x1p30f);
		setup2.state = &osc2;
		if (scenario.feedback_toggles && (b / 37) % 2 != 0) {
			setup1.params.shape = ramp(0.6f, 0.62f);
		}
		WarperSetup warper1{
		    .type = WarpType::FM,
		    .target = Target::OSC1,
		    .params = {.timbre = ramp(1.32f, 1.32f), .colour = ramp(0.2f + t, 0.202f + t), .shape = ramp(0, 0)},
		    .state = &warp1};
		WarperSetup warper2{.type = WarpType::FM,
		                    .target = Target::OSC2,
		                    .params = {.timbre = ramp(0.87f, 0.87f), .colour = ramp(0.5f, 0.6f), .shape = ramp(0, 0)},
		                    .state = &warp2};
		if (scenario.shared_target && (b / 23) % 2 != 0) {
			warper2.target = Target::OSC1;
		}
		if (scenario.warper_feedback && (b / 29) % 2 != 0) {
			warper1.params.shape = ramp(0.8f, 0.85f);
		}
		if (scenario.sync) {
			warper1.type = WarpType::SYNC;
			// The master at the note, the slave swept up from twice it (the ratio)
			warper1.params.timbre = ramp(2.f + (3.f * t), 2.f + (3.f * (t + 0.0025f)));
			setup1.band_limit = true;
		}
		if (scenario.shaped) {
			setup1.params = {.timbre = ramp(0.3f, 0.3f), .colour = ramp(-0.4f, -0.4f), .shape = ramp(0.5f, 0.5f)};
			setup2.params = {.timbre = ramp(-0.6f, -0.6f), .colour = ramp(0.2f, 0.2f), .shape = ramp(0.25f, 0.25f)};
		}
		if (scenario.ring) {
			warper1.type = WarpType::RING;
		}
		if (scenario.light) {
			warper1.params.colour = ramp(0.002f, 0.0021f);
			warper2.params.colour = ramp(0.001f, 0.001f);
		}
		const std::array<const OscillatorSetup*, 2> oscillators{&setup1, &setup2};
		analog::render_part(
		    oscillators, {warper1, warper2}, true,
		    {reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(block.data()), static_cast<size_t>(n)},
		    analog::Output::REPLACE, scratch);
		out.insert(out.end(), block.begin(), block.begin() + n);
	}
	analog::testing::fuse_warpers = true;
	return out;
}

/// The largest difference between the fused and unfused renders, in Q31 steps
int64_t worst_difference(const Scenario& scenario) {
	const std::vector<int32_t> fused = render(scenario, true);
	const std::vector<int32_t> unfused = render(scenario, false);
	int64_t worst = 0;
	for (size_t i = 0; i < fused.size(); i++) {
		worst = std::max(worst, std::abs(static_cast<int64_t>(fused[i]) - static_cast<int64_t>(unfused[i])));
	}
	return worst;
}

/// The RMS of a sine carrier ring modulated by warper 1 at @p depth (its colour), over its RMS unmodulated
double ring_level(float depth) {
	static analog::Scratch scratch;
	auto rms = [&](WarpType type) {
		UnitState osc = UnitState::starting_at(0);
		UnitState warp = UnitState::starting_at(0x40000000);
		UnitState unused = UnitState::starting_at(0);
		auto ramp = [](float value) { return BlockParams::Ramp{.start = value, .end = value}; };
		const OscillatorSetup setup{
		    .model = Model::SINE,
		    .increment = 0x01000000u,
		    .params = {.timbre = ramp(0), .colour = ramp(0), .shape = ramp(0)},
		    .gain = ramp(0x1p30f),
		    .band_limit = false,
		    .state = &osc,
		};
		// An irrational ratio, so the two don't lock and the level is the long-run one
		const std::array<WarperSetup, 2> warpers{
		    WarperSetup{.type = type,
		                .target = Target::OSC1,
		                .params = {.timbre = ramp(1.41421356f), .colour = ramp(depth), .shape = ramp(0)},
		                .state = &warp},
		    WarperSetup{.type = WarpType::OFF,
		                .target = Target::OSC2,
		                .params = {.timbre = ramp(1), .colour = ramp(0), .shape = ramp(0)},
		                .state = &unused}};
		std::vector<int32_t> block(64);
		double sum = 0;
		for (int b = 0; b < 2000; b++) {
			analog::render_part(
			    {&setup, nullptr}, warpers, true,
			    {reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(block.data()), block.size()},
			    analog::Output::REPLACE, scratch);
			for (const int32_t sample : block) {
				sum += static_cast<double>(sample) * static_cast<double>(sample);
			}
		}
		return std::sqrt(sum);
	};
	return rms(WarpType::RING) / rms(WarpType::OFF);
}

/// A saw synced by warper 1 at @p ratio, its oscillator at a period of 64 samples: the most any sample differs from the
/// one a period later, over its largest value (0 if it repeats at the oscillator's pitch)
/// The most core @p C's own edge sizes (C::edge_size()) differ from the driver's measurement by evaluating the core
/// around each edge, over random settings, in what band limiting uses: a jump's jump, and a corner's slope change
/// (relative to its size; the measurement takes slopes over 1/256 of a cycle, so a jump's measured slope change is
/// only the wave's curvature either side, unused). They must agree, or band limiting goes wrong with no
/// fused-versus-stored check noticing (both paths use the same sizes)
template <class C>
double edge_size_error() {
	std::mt19937 rng(7);
	std::uniform_real_distribution<float> u(-1.f, 1.f);
	double worst = 0;
	for (int trial = 0; trial < 2000; trial++) {
		auto pick = [&] { return trial % 5 == 0 ? 0.f : u(rng); };
		const float timbre = pick();
		const float colour = pick();
		const float shape = std::abs(pick());
		const BlockParams params{.timbre = {timbre, timbre}, .colour = {colour, colour}, .shape = {shape, shape}};
		const typename C::Coeffs coeffs = C::coeffs(params);
		const analog::ParamRamps ramps{params, 1.f / 64.f};
		for (const analog::Edge& edge : C::edges(coeffs)) {
			const analog::EdgeSize own = C::edge_size(coeffs, edge);
			const analog::EdgeSize measured =
			    analog::driver_internal::edge_size<C>(coeffs, ramps.lanes_at(Argon<uint32_t>{0u}, -1), edge.phase);
			if (edge.kind == analog::Edge::Kind::JUMP) {
				worst = std::max(worst, std::abs(static_cast<double>(own.jump - measured.jump)));
			}
			else {
				const double turn = std::max(std::abs(static_cast<double>(own.slope_change)), 1.0);
				worst = std::max(worst, std::abs(static_cast<double>(own.slope_change - measured.slope_change)) / turn);
			}
		}
	}
	return worst;
}

double synced_period_error(float ratio) {
	static analog::Scratch scratch;
	UnitState osc = UnitState::starting_at(0);
	UnitState warp = UnitState::starting_at(0);
	UnitState unused = UnitState::starting_at(0);
	auto ramp = [](float value) { return BlockParams::Ramp{.start = value, .end = value}; };
	const OscillatorSetup setup{
	    .model = Model::SAW,
	    .increment = 1u << 26, // 64 samples a cycle
	    .params = {.timbre = ramp(0), .colour = ramp(0), .shape = ramp(0)},
	    .gain = ramp(0x1p30f),
	    .band_limit = false,
	    .state = &osc,
	};
	const std::array<WarperSetup, 2> warpers{
	    WarperSetup{.type = WarpType::SYNC,
	                .target = Target::OSC1,
	                .params = {.timbre = ramp(ratio), .colour = ramp(0), .shape = ramp(0)},
	                .state = &warp},
	    WarperSetup{.type = WarpType::OFF,
	                .target = Target::OSC2,
	                .params = {.timbre = ramp(1), .colour = ramp(0), .shape = ramp(0)},
	                .state = &unused}};
	std::vector<int32_t> out;
	std::vector<int32_t> block(32);
	for (int b = 0; b < 40; b++) {
		analog::render_part({&setup, nullptr}, warpers, true,
		                    {reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(block.data()), block.size()},
		                    analog::Output::REPLACE, scratch);
		out.insert(out.end(), block.begin(), block.end());
	}
	int64_t worst = 0;
	int64_t largest = 1;
	for (size_t i = 128; i + 64 < out.size(); i++) {
		worst = std::max(worst, std::abs(static_cast<int64_t>(out[i + 64]) - static_cast<int64_t>(out[i])));
		largest = std::max(largest, std::abs(static_cast<int64_t>(out[i])));
	}
	return static_cast<double>(worst) / static_cast<double>(largest);
}

/// Band limiting fused puts each correction straight into the Q31 output, where unfused they're summed in float first,
/// and works out each crossing's fraction by division where the stored path uses a refined reciprocal estimate: they
/// round differently, more so on a host that fuses multiply-adds (the A9 doesn't). 2^12 steps is −114 dB of full scale
constexpr int64_t kRounding = 1 << 12;

/// A sine with no warper on (render_part(), which renders it through the same loop as a warped one, reading no
/// offsets) against render_unit()'s own path on its plain ramp, then each sample at its gain: the largest difference,
/// in Q31 steps, over blocks of random lengths with its shape and colour moving
int64_t unwarped_sine_error() {
	static analog::Scratch scratch;
	UnitState part_state = UnitState::starting_at(0x12345678);
	UnitState unit_state = part_state;
	std::vector<int32_t> block(analog::kMaxBlock + 4);
	std::vector<float> work(analog::kMaxBlock + 4);
	std::vector<uint32_t> phases(analog::kMaxBlock);
	uint32_t random = 7;
	int64_t worst = 0;
	for (int b = 0; b < 200; b++) {
		random = (random * 1664525u) + 1013904223u;
		const int n = 16 + static_cast<int>((random >> 8) % 100);
		const float t = static_cast<float>(b) / 200.f;
		const BlockParams params{.timbre = {0.f, 0.f}, .colour = {t, t + 0.005f}, .shape = {1.f - t, 0.995f - t}};
		const BlockParams::Ramp gain{.start = (0.3f + (0.2f * t)) * 0x1p30f,
		                             .end = (0.3f + (0.2f * t) + 0.001f) * 0x1p30f};
		const OscillatorSetup setup{.model = Model::SINE,
		                            .increment = 0x00800000u + (static_cast<uint32_t>(b) * 30011u),
		                            .params = params,
		                            .gain = gain,
		                            .band_limit = true,
		                            .state = &part_state};
		analog::render_part(
		    {&setup, nullptr}, {WarperSetup{}, WarperSetup{}}, true,
		    {reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(block.data()), static_cast<size_t>(n)},
		    analog::Output::REPLACE, scratch);
		const std::span<const float> samples = analog::render_unit<analog::SineCore>(
		    work, n, setup.increment, params, analog::Effects{}, true, unit_state, phases);
		const float per_sample = (gain.end - gain.start) / static_cast<float>(n);
		for (int k = 0; k < n; k++) {
			const float level = gain.start + (per_sample * static_cast<float>(k + 1));
			const auto expected = static_cast<int64_t>(samples[k] * level);
			worst = std::max(worst, std::abs(expected - static_cast<int64_t>(block[k])));
		}
	}
	return worst;
}

/// Synced, a pulse narrower or wider than a square comes out up to 2^12 steps apart (about 3000 at timbre 0.3, against
/// 150 at 0): fused, its edges between restarts are band limited on the ramp, each crossing's fraction from the
/// increment's reciprocal; unfused, from each step's refined reciprocal estimate, which is good to about 1e−5. On a
/// full scale jump that's a few thousand steps. Twice kRounding, −108 dB
constexpr int64_t kSyncRounding = 1 << 13;

} // namespace

// clang-format off
describe va_fusion("Virtual analog fused warpers", $ {
	context("FM", _ {
		it("renders sine carriers exactly as unfused", _ {
			expect(worst_difference({})).to_equal(int64_t{0});
		});
		it("renders saw carriers exactly as unfused", _ {
			expect(worst_difference({.model = Model::SAW})).to_equal(int64_t{0});
		});
		it("renders a fed back sine carrier as unfused", _ {
			expect(worst_difference({.feedback_toggles = true})).to_equal(int64_t{0});
		});
		it("moves on and off as a second warper shares the carrier, without a step", _ {
			expect(worst_difference({.shared_target = true})).to_equal(int64_t{0});
		});
		it("renders a fed back warper as unfused", _ {
			expect(worst_difference({.warper_feedback = true})).to_equal(int64_t{0});
		});
		it("band limits saw carriers as the stored path does, within rounding", _ {
			expect(worst_difference({.model = Model::SAW, .band_limited = true})).to_be_less_than(kRounding);
		});
		it("band limits square carriers as the stored path does, within rounding", _ {
			expect(worst_difference({.model = Model::SQUARE, .band_limited = true})).to_be_less_than(kRounding);
		});
		it("band limits with fed back warpers and as fusion moves on and off, within rounding", _ {
			expect(worst_difference({.model = Model::SAW, .feedback_toggles = true, .shared_target = true,
			                         .warper_feedback = true, .band_limited = true}))
			    .to_be_less_than(kRounding);
		});
		it("band limits light FM, stepping between crossings, within rounding", _ {
			expect(worst_difference({.model = Model::SAW, .band_limited = true, .light = true}))
			    .to_be_less_than(kRounding);
			expect(worst_difference({.model = Model::SQUARE, .band_limited = true, .light = true}))
			    .to_be_less_than(kRounding);
		});
	});

	context("unwarped", _ {
		it("renders a sine through the warped loop as render_unit() renders it, within rounding", _ {
			expect(unwarped_sine_error()).to_be_less_than(kRounding);
		});
	});

	context("shaped cores", _ {
		it("render FM'd as unfused, within rounding", _ {
			for (const Model model : {Model::SINE, Model::SAW, Model::SQUARE}) {
				expect(worst_difference({.model = model, .band_limited = true, .shaped = true}))
				    .to_be_less_than(kRounding);
				expect(worst_difference({.model = model, .band_limited = true, .light = true, .shaped = true}))
				    .to_be_less_than(kRounding);
			}
		});
		it("render synced and ring modulated as unfused, within rounding", _ {
			for (const Model model : {Model::SINE, Model::SAW, Model::SQUARE}) {
				expect(worst_difference({.model = model, .sync = true, .shaped = true})).to_be_less_than(kSyncRounding);
				expect(worst_difference({.model = model, .ring = true, .band_limited = true, .shaped = true}))
				    .to_be_less_than(kRounding);
			}
		});
	});

	context("sync", _ {
		it("sounds at the oscillator's pitch, whatever the ratio", _ {
			for (const float ratio : {1.5f, 2.37f, 3.f}) {
				expect(synced_period_error(ratio)).to_be_less_than(1e-3);
			}
		});
		it("restarts a sine slave as unfused, within rounding", _ {
			expect(worst_difference({.sync = true})).to_be_less_than(kRounding);
		});
		it("restarts a saw slave as unfused, within rounding", _ {
			expect(worst_difference({.model = Model::SAW, .sync = true})).to_be_less_than(kRounding);
		});
		it("restarts a square slave as unfused, within rounding", _ {
			expect(worst_difference({.model = Model::SQUARE, .sync = true})).to_be_less_than(kRounding);
		});
		it("moves on and off as a second warper shares the slave, within rounding", _ {
			expect(worst_difference({.model = Model::SAW, .shared_target = true, .sync = true}))
			    .to_be_less_than(kRounding);
		});
	});

	context("edge sizes", _ {
		it("are a core's own exactly as measured by evaluating it", _ {
			expect(edge_size_error<analog::SawCore>()).to_be_less_than(1e-5);
			expect(edge_size_error<analog::SquareCore>()).to_be_less_than(1e-5);
		});
	});

	context("ring", _ {
		it("multiplies by the warper's sine at full depth, and by 1 at none", _ {
			// A sine times an unrelated sine has half the power: √½ the level. At none, the carrier as it was
			expect(ring_level(1.f)).to_be_between(0.69, 0.725);
			expect(ring_level(0.f)).to_be_between(0.9999, 1.0001);
			// Halfway, the multiplier ½ + ½ sine: power ½ · (¼ + ⅛) against ½
			expect(ring_level(0.5f)).to_be_between(0.60, 0.625);
		});
		it("multiplies a carrier as unfused, with the other warper fused, within rounding", _ {
			expect(worst_difference({.ring = true})).to_be_less_than(kRounding);
			expect(worst_difference({.model = Model::SAW, .ring = true, .band_limited = true}))
			    .to_be_less_than(kRounding);
		});
		it("multiplies a carrier that a second warper FMs, within rounding", _ {
			expect(worst_difference({.model = Model::SQUARE, .shared_target = true, .ring = true, .band_limited = true}))
			    .to_be_less_than(kRounding);
		});
	});
});

CPPSPEC_SPEC(va_fusion)
