#include "dsp/fixed/osc/analog/part.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

// The virtual analog engine renders a warper inside its target's own pass where it can (fused: FM's sine straight into
// its carrier's phase, sync's restarts in the slave's), rather than rendering it ahead and storing what it does. These
// check the fused paths against the ones they stand in for, block by block, including blocks that move between the
// two mid-note.

namespace {

namespace analog = deluge::dsp::fixed::analog;
using analog::BlockParams;
using analog::FeedbackPath;
using analog::Model;
using analog::OscillatorSetup;
using analog::Target;
using analog::UnitState;
using analog::WarperSetup;
using analog::WarpType;

/// What each scenario changes from the base: two sine carriers, each FM'd by a warper of its own
struct Scenario {
	Model model = Model::SINE;     ///< Both oscillators'
	bool feedback_toggles = false; ///< Oscillator 1 fed back in some blocks (fusion off then)
	bool shared_target = false;    ///< Warper 2 on oscillator 1 in some blocks (fusion off then)
	bool warper_feedback = false;  ///< Warper 1 fed back in some blocks (fusion off then)
	bool sync = false;             ///< Warper 1 syncs oscillator 1 (band limited), its pitch swept
	bool band_limited = false;     ///< Both oscillators band limited
	bool light = false;            ///< Shallow FM: a tight bound, so band limiting fused jumps far between crossings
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
		    .base_increment = 0x01000000u,
		    .params = flat,
		    .feedback = ramp(0, 0),
		    .gain = ramp((0.3f + 0.1f * t) * 0x1p30f, (0.3f + 0.1f * (t + 0.0025f)) * 0x1p30f),
		    .band_limit = scenario.band_limited,
		    .state = &osc1,
		};
		OscillatorSetup setup2 = setup1;
		setup2.increment = 0x01800000u;
		setup2.gain = ramp(0.2f * 0x1p30f, 0.25f * 0x1p30f);
		setup2.state = &osc2;
		if (scenario.feedback_toggles && (b / 37) % 2 != 0) {
			setup1.feedback = ramp(0.05f, 0.05f);
		}
		WarperSetup warper1{
		    .type = WarpType::FM,
		    .target = Target::OSC1,
		    .params = {.timbre = ramp(0.1f, 0.1f), .colour = ramp(0.2f + t, 0.202f + t), .shape = ramp(0, 0)},
		    .feedback_path = FeedbackPath::EXACT,
		    .state = &warp1};
		WarperSetup warper2{.type = WarpType::FM,
		                    .target = Target::OSC2,
		                    .params = {.timbre = ramp(-0.05f, -0.05f), .colour = ramp(0.5f, 0.6f), .shape = ramp(0, 0)},
		                    .feedback_path = FeedbackPath::EXACT,
		                    .state = &warp2};
		if (scenario.shared_target && (b / 23) % 2 != 0) {
			warper2.target = Target::OSC1;
		}
		if (scenario.warper_feedback && (b / 29) % 2 != 0) {
			warper1.params.shape = ramp(0.3f, 0.3f);
		}
		if (scenario.sync) {
			warper1.type = WarpType::SYNC;
			warper1.params.timbre = ramp(-0.2f, -0.2f);                            // the master below the note
			setup1.increment = 0x02000000u + (static_cast<uint32_t>(b) * 300000u); // the slave swept up
			setup1.band_limit = true;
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

/// Band limiting fused puts each correction straight into the Q31 output, where unfused they're summed in float first,
/// and works out each crossing's fraction by division where the stored path uses a refined reciprocal estimate: they
/// round differently, more so on a host that fuses multiply-adds (the A9 doesn't). 2^12 steps is −114 dB of full scale
constexpr int64_t kRounding = 1 << 12;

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
		it("moves on and off as the carrier's feedback does, without a step", _ {
			expect(worst_difference({.feedback_toggles = true})).to_equal(int64_t{0});
		});
		it("moves on and off as a second warper shares the carrier, without a step", _ {
			expect(worst_difference({.shared_target = true})).to_equal(int64_t{0});
		});
		it("moves on and off as the warper's feedback does, without a step", _ {
			expect(worst_difference({.warper_feedback = true})).to_equal(int64_t{0});
		});
		it("band limits saw carriers as the stored path does, within rounding", _ {
			expect(worst_difference({.model = Model::SAW, .band_limited = true})).to_be_less_than(kRounding);
		});
		it("band limits square carriers as the stored path does, within rounding", _ {
			expect(worst_difference({.model = Model::SQUARE, .band_limited = true})).to_be_less_than(kRounding);
		});
		it("band limits as fusion moves on and off, within rounding", _ {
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

	context("sync", _ {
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
});

CPPSPEC_SPEC(va_fusion)
