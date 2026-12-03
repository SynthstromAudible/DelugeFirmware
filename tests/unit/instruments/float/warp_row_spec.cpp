// The warp engine row: its params are numbered from 0 with defaults in range; its controls are the warp stage's,
// SVF's and amplifier's blocks for the params and the note; the envelope's params are the only ones in Shared.

#include "instruments/float/engine_row.h"
#include "instruments/float/rows/warp_row.h"

#include <cppspec.hpp>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using namespace deluge::instruments::fp;
namespace sfp = deluge::synth::fp;
namespace warp = deluge::dsp::fp::warp;

[[nodiscard]] std::vector<float> defaults() {
	std::vector<float> v;
	for (const auto& p : WarpRow::params()) {
		v.push_back(p.default_value);
	}
	return v;
}

[[nodiscard]] sfp::WarpSound sound() {
	sfp::WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {sfp::WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = sfp::Modulator::OTHER_OSC},
	                      sfp::WarpSlotSound{.mode = warp::Mode::FOLD}}};
	s.osc[1] = {.shape = warp::Shape::TRIANGLE};
	return s;
}

void set(std::vector<float>& values, WarpParam p, float v) {
	values[static_cast<uint32_t>(p)] = v;
}

} // namespace

// clang-format off
describe warp_row("the warp engine row", ${
	it("numbers its params 0 to n-1 with defaults in range", _ {
		uint32_t expected = 0;
		for (const auto& p : WarpRow::params()) {
			expect(p.id.value).to_equal(expected++);
			expect(p.default_value >= p.min && p.default_value <= p.max).to_equal(true);
		}
		expect(expected).to_equal(kWarpParamCount);
	});

	it("builds the envelope into the settings new notes start with, never into Shared", _ {
		auto slow = defaults();
		set(slow, WarpParam::ATTACK, 1.f);
		const RowContext rc{};
		expect(WarpRow::shared_for(sound(), slow, rc) == WarpRow::shared_for(sound(), defaults(), rc)).to_equal(true);
		const auto a = std::get<2>(WarpRow::settings_for(slow, rc)).program;
		const auto b = std::get<2>(WarpRow::settings_for(defaults(), rc)).program;
		expect(std::memcmp(&a, &b, sizeof a)).not_().to_equal(0);
	});
	it("builds the warp stage's block from its params and the note, at unit gain (velocity comes by the matrix)", _ {
		auto values = defaults();
		set(values, WarpParam::OSC1_LEVEL, 0.25f);
		set(values, WarpParam::SLOT1A_DEPTH, 0.5f);
		const RowContext rc{};
		const WarpRow::Shared shared = WarpRow::shared_for(sound(), values, rc);
		const PartInput part{.on = {.note = 60.f, .velocity = 0.5f}};
		WarpRow::Blocks blocks{};
		WarpRow::controls(shared, values, part, rc, blocks);
		const sfp::WarpPartControls controls = detail::warp_controls(values, part, rc);
		expect(controls.level1).to_equal(0.25f);
		expect(controls.slots[0][0].depth).to_equal(0.5f);
		const auto want = sfp::WarpStage::block(std::get<0>(shared), controls);
		expect(std::memcmp(&std::get<0>(blocks), &want, sizeof want)).to_equal(0);
		expect(std::get<2>(blocks).gain).to_equal(1.f);
	});

	it("plays A4 at 440 Hz and raises it an octave for a tuning of 12", _ {
		const auto values = defaults();
		const RowContext rc{.sample_rate = 44000.f};
		const auto a4 = detail::warp_controls(values, PartInput{.on = {.note = 69.f}}, rc);
		expect(a4.osc[0].frequency).to_equal(0.01f);
		const auto plain = detail::warp_controls(values, PartInput{.on = {.note = 60.f}}, rc);
		const auto bent = detail::warp_controls(values, PartInput{.on = {.note = 60.f}, .tuning = 12.f}, rc);
		expect(bent.osc[0].frequency).to_be_within(plain.osc[0].frequency * 1e-6f).of(plain.osc[0].frequency * 2.f);
	});

	it("puts osc 2 its transpose above osc 1", _ {
		auto values = defaults();
		set(values, WarpParam::OSC2_TRANSPOSE, 12.f);
		const auto c = detail::warp_controls(values, PartInput{.on = {.note = 60.f}}, RowContext{});
		expect(c.osc[1].frequency).to_be_within(c.osc[0].frequency * 1e-6f).of(c.osc[0].frequency * 2.f);
	});

	it("marks only the envelope's params as the settings', and none as Shared's", _ {
		for (const auto& p : WarpRow::params()) {
			const bool envelope = p.id.value >= static_cast<uint32_t>(WarpParam::ATTACK);
			expect(WarpRow::settings_param(p.id)).to_equal(envelope);
			expect(WarpRow::shared_param(p.id)).to_equal(false);
		}
	});

	it("declares each param's mod space: times and the cutoff in octaves, levels as a square law", _ {
		for (const auto& p : WarpRow::params()) {
			const std::string_view n = p.name;
			const bool log = n == "cutoff" || n == "attack" || n == "decay" || n == "release";
			const bool level = n == "osc1Level" || n == "osc2Level" || n == "noiseLevel" || n == "sustain";
			const auto want = log ? deluge::plugin::ModSpace::LOG
			                      : (level ? deluge::plugin::ModSpace::LEVEL : deluge::plugin::ModSpace::LINEAR);
			expect(static_cast<int>(p.space)).to_equal(static_cast<int>(want));
			expect(static_cast<int>(p.scope)).to_equal(static_cast<int>(deluge::plugin::ModScope::PART));
			if (log) {
				expect(p.min).to_be_greater_than(0.f);
			}
		}
	});

	it("books the warp sound's costs", _ {
		const sfp::CostTable got = WarpRow::costs_for(sound());
		const sfp::CostTable want = sfp::warp_costs_for(sound());
		expect(got.mono).to_equal(want.mono);
		expect(got.poly4).to_equal(want.poly4);
	});
});
// clang-format on

CPPSPEC_SPEC(warp_row)
