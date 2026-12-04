// The warp engine row: its params are numbered from 0 with defaults in range; its controls are the warp stage's,
// SVF's and amplifier's blocks for the params and the note, a bank's lanes as one part each; none is in Shared, and the
// amp program it is given (the layer's ENV 1) becomes its settings.

#include "instruments/float/engine_row.h"
#include "instruments/float/rows/warp_row.h"

#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"

#include <array>
#include <bit>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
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

/// One part's warp controls: the bank form over one lane.
[[nodiscard]] sfp::WarpPartControls controls_for(std::span<const float> values, const PartInput& part,
                                                 const RowContext& rc) {
	return detail::warp_controls<float>(values, std::span<const PartInput, 1>{&part, 1}, rc);
}

/// Whether lane @p l of the bank's @p bank holds one part's @p one, bit for bit: the warp and amp blocks whole (no
/// padding), the SVF's by its gains (its mode byte is padded).
template <class Bank>
[[nodiscard]] bool lane_is(const Bank& bank, std::size_t l, const WarpRow::Blocks& one) {
	const auto same = [&]<class S>(const auto& packed, const S& scalar) {
		const S got = deluge::dsp::get_lane<S>(packed, l);
		return std::memcmp(&got, &scalar, sizeof got) == 0;
	};
	const auto& svf = std::get<1>(one);
	const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
	const auto lane = [&](const auto& v) { return bits(v.get(l)); };
	const bool svf_same = lane(std::get<1>(bank).k) == bits(svf.k) && lane(std::get<1>(bank).a1) == bits(svf.a1)
	                      && lane(std::get<1>(bank).a2) == bits(svf.a2) && lane(std::get<1>(bank).a3) == bits(svf.a3);
	return same(std::get<0>(bank), std::get<0>(one)) && svf_same && same(std::get<2>(bank), std::get<2>(one));
}

/// How many lanes of an N-lane bank's blocks differ from one part's (SUPER, PW_ASYM, FM phase and fold; notes,
/// transposes, depths, cutoffs and Qs across the lanes).
template <std::size_t N>
[[nodiscard]] std::size_t bank_differs() {
	using PN = deluge::dsp::Pack<float, N>;
	sfp::WarpSound s = sound();
	s.osc[1].slots[0] = sfp::WarpSlotSound{.mode = warp::Mode::SUPER};
	s.osc[1].slots[1] = sfp::WarpSlotSound{.mode = warp::Mode::PW_ASYM};
	const RowContext rc{.sample_rate = 48000.f};
	const WarpRow::Shared shared = WarpRow::shared_for(s, defaults(), rc);
	const std::array<PartInput, 4> all{PartInput{.on = {.note = 36.f}}, PartInput{.on = {.note = 61.f}, .tuning = 0.3f},
	                                   PartInput{.on = {.note = 79.f}},
	                                   PartInput{.on = {.note = 104.f}, .tuning = -2.f}};
	std::array<PartInput, N> parts{};
	std::array<std::vector<float>, N> lanes{};
	for (std::size_t l = 0; l < N; ++l) {
		parts[l] = all[l * (4 / N)];
		lanes[l] = defaults();
		const auto t = static_cast<float>(l * (4 / N)) / 3.f;
		set(lanes[l], WarpParam::OSC2_TRANSPOSE, -7.f + (19.f * t));
		set(lanes[l], WarpParam::SLOT1A_DEPTH, t);
		set(lanes[l], WarpParam::SLOT1B_DEPTH, 1.f - t);
		set(lanes[l], WarpParam::SLOT2A_DEPTH, 0.2f + (0.5f * t));
		set(lanes[l], WarpParam::SLOT2B_DEPTH, 0.9f * t);
		set(lanes[l], WarpParam::SLOT2A_WET, 1.f - (0.5f * t));
		set(lanes[l], WarpParam::OSC2_LEVEL, 0.3f * t);
		set(lanes[l], WarpParam::CUTOFF, 200.f + (15000.f * t * t));
		set(lanes[l], WarpParam::RESONANCE, 0.6f + (20.f * t));
	}
	std::vector<PN> values(lanes[0].size());
	for (std::size_t id = 0; id < values.size(); ++id) {
		for (std::size_t l = 0; l < N; ++l) {
			values[id].set(l, lanes[l][id]);
		}
	}
	WarpRow::BlocksT<PN> bank{};
	WarpRow::controls<PN>(shared, values, std::span<const PartInput, N>{parts}, rc, bank);
	std::size_t differ = 0;
	for (std::size_t l = 0; l < N; ++l) {
		WarpRow::Blocks one{};
		WarpRow::controls<float>(shared, lanes[l], std::span<const PartInput, 1>{&parts[l], 1}, rc, one);
		differ += lane_is(bank, l, one) ? 0 : 1;
	}
	return differ;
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

	it("builds the amp program it is given into the settings, as fp::Envelope's coefficients", _ {
		const RowContext rc{};
		const auto program = deluge::dsp::fp::adsr(4410.f, 300.f, 0.5f, 900.f, {});
		const auto a = std::get<2>(WarpRow::settings_for(program, rc)).program;
		const auto b = deluge::dsp::fp::Envelope::coefficients({.program = program});
		expect(std::memcmp(&a, &b, sizeof a)).to_equal(0);
	});
	it("builds the warp stage's block from its params and the note, at unit gain (velocity comes by the matrix)", _ {
		auto values = defaults();
		set(values, WarpParam::OSC1_LEVEL, 0.25f);
		set(values, WarpParam::SLOT1A_DEPTH, 0.5f);
		const RowContext rc{};
		const WarpRow::Shared shared = WarpRow::shared_for(sound(), values, rc);
		const PartInput part{.on = {.note = 60.f, .velocity = 0.5f}};
		WarpRow::Blocks blocks{};
		WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, rc, blocks);
		const sfp::WarpPartControls controls = controls_for(values, part, rc);
		expect(controls.level1).to_equal(0.25f);
		expect(controls.slots[0][0].depth).to_equal(0.5f);
		const auto want = sfp::WarpStage::block(std::get<0>(shared), controls);
		expect(std::memcmp(&std::get<0>(blocks), &want, sizeof want)).to_equal(0);
		expect(std::get<2>(blocks).gain).to_equal(1.f);
	});

	it("builds a bank's blocks as one part's in each lane, bit for bit, Poly4 and Poly2", _ {
		expect(bank_differs<4>()).to_equal(std::size_t{0});
		expect(bank_differs<2>()).to_equal(std::size_t{0});
	});

	it("plays A4 at 440 Hz and raises it an octave for a tuning of 12", _ {
		const auto values = defaults();
		const RowContext rc{.sample_rate = 44000.f};
		const auto a4 = controls_for(values, PartInput{.on = {.note = 69.f}}, rc);
		expect(a4.osc[0].frequency).to_equal(0.01f);
		const auto plain = controls_for(values, PartInput{.on = {.note = 60.f}}, rc);
		const auto bent = controls_for(values, PartInput{.on = {.note = 60.f}, .tuning = 12.f}, rc);
		expect(bent.osc[0].frequency).to_be_within(plain.osc[0].frequency * 1e-6f).of(plain.osc[0].frequency * 2.f);
	});

	it("puts osc 2 its transpose above osc 1", _ {
		auto values = defaults();
		set(values, WarpParam::OSC2_TRANSPOSE, 12.f);
		const auto c = controls_for(values, PartInput{.on = {.note = 60.f}}, RowContext{});
		expect(c.osc[1].frequency).to_be_within(c.osc[0].frequency * 1e-6f).of(c.osc[0].frequency * 2.f);
	});

	it("marks none of its params as Shared's", _ {
		for (const auto& p : WarpRow::params()) {
			expect(WarpRow::shared_param(p.id)).to_equal(false);
		}
	});

	it("declares each param's mod space: the cutoff in octaves, levels as a square law", _ {
		for (const auto& p : WarpRow::params()) {
			const std::string_view n = p.name;
			const bool log = n == "cutoff";
			const bool level = n == "osc1Level" || n == "osc2Level" || n == "noiseLevel";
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
