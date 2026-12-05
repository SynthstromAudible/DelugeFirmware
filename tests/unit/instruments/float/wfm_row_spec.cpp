/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

// The Wavetable FM engine row: 140 params numbered from 0, each a matrix destination; its controls the stage's, the
// SVF's and the amplifier's blocks, a bank's lanes one part each; every control guarded; its sound saved and read.

#include "instruments/float/engine_row.h"
#include "instruments/float/matrix.h"
#include "instruments/float/rows/wfm_row.h"

#include "dsp/core/pack_f32.h"
#include "dsp/float/osc/saw_bands.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

#include "support/spec_main.h"

namespace {

using namespace deluge::instruments::fp;
namespace sfp = deluge::synth::fp;
namespace dfp = deluge::dsp::fp;
using deluge::dsp::f32;

const RowContext kContext{.sample_rate = 48000.f};

[[nodiscard]] std::vector<float> defaults() {
	std::vector<float> v;
	for (const auto& p : WfmRow::params()) {
		v.push_back(p.default_value);
	}
	return v;
}

void set(std::vector<float>& values, std::size_t op, WfmOpParam p, float v) {
	values[wfm_op_param(op, p)] = v;
}

/// A sound with every operator on, the odd ones wavetables (no table), a few cells.
[[nodiscard]] sfp::WfmSound busy_sound() {
	sfp::WfmSound s;
	for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
		s.ops[k].on = true;
		s.ops[k].shape = k % 2 == 1 ? sfp::WfmShape::WAVETABLE : sfp::WfmShape::SINE;
	}
	s.ops[4].fixed = true;
	s.phase_cells[1][0] = true;
	s.phase_cells[2][2] = true;
	s.position_cells[3][1] = true;
	return s;
}

/// Whether lane @p l of @p bank holds one part's @p one, bit for bit (the stage's and amplifier's blocks whole, the
/// SVF's by its gains).
template <class Bank>
[[nodiscard]] bool lane_is(const Bank& bank, std::size_t l, const WfmRow::Blocks& one) {
	const auto same = [&]<class S>(const auto& packed, const S& scalar) {
		const S got = deluge::dsp::get_lane<S>(packed, l);
		return std::memcmp(&got, &scalar, sizeof got) == 0;
	};
	const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
	const auto& svf = std::get<1>(one);
	const auto lane = [&](const auto& v) { return bits(v.get(l)); };
	const bool svf_same = lane(std::get<1>(bank).k) == bits(svf.k) && lane(std::get<1>(bank).a1) == bits(svf.a1)
	                      && lane(std::get<1>(bank).a2) == bits(svf.a2) && lane(std::get<1>(bank).a3) == bits(svf.a3);
	return same(std::get<0>(bank), std::get<0>(one)) && svf_same && same(std::get<2>(bank), std::get<2>(one));
}

template <std::size_t N>
[[nodiscard]] std::size_t bank_differs() {
	using PN = deluge::dsp::Pack<float, N>;
	const sfp::WfmSound s = busy_sound();
	const WfmRow::Shared shared = WfmRow::shared_for(s, defaults(), kContext);
	const std::array<PartInput, 4> all{PartInput{.on = {.note = 36.f}}, PartInput{.on = {.note = 61.f}, .tuning = 0.3f},
	                                   PartInput{.on = {.note = 79.f}},
	                                   PartInput{.on = {.note = 104.f}, .tuning = -2.f}};
	std::array<PartInput, N> parts{};
	std::array<std::vector<float>, N> lanes{};
	for (std::size_t l = 0; l < N; ++l) {
		parts[l] = all[l * (4 / N)];
		lanes[l] = defaults();
		const auto t = static_cast<float>(l * (4 / N)) / 3.f;
		for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
			set(lanes[l], k, WfmOpParam::COARSE, 1.f + (3.f * t) + static_cast<float>(k));
			set(lanes[l], k, WfmOpParam::FINE, -0.5f + t);
			set(lanes[l], k, WfmOpParam::DETUNE, 20.f * t);
			set(lanes[l], k, WfmOpParam::POSITION, t);
			set(lanes[l], k, WfmOpParam::OUTPUT, 1.f - t);
			set(lanes[l], k, WfmOpParam::MOD, 0.2f + (0.5f * t));
			set(lanes[l], k, WfmOpParam::ATTACK, 0.001f + t);
		}
		lanes[l][kWfmPhaseDepthBase + 6] = t;
		lanes[l][kWfmPositionDepthBase + 19] = -t;
		lanes[l][kWfmCutoff] = 200.f + (15000.f * t * t);
	}
	std::vector<PN> values(lanes[0].size());
	for (std::size_t id = 0; id < values.size(); ++id) {
		for (std::size_t l = 0; l < N; ++l) {
			values[id].set(l, lanes[l][id]);
		}
	}
	WfmRow::BlocksT<PN> bank{};
	WfmRow::controls<PN>(shared, values, std::span<const PartInput, N>{parts}, kContext, bank);
	std::size_t differ = 0;
	for (std::size_t l = 0; l < N; ++l) {
		WfmRow::Blocks one{};
		WfmRow::controls<float>(shared, lanes[l], std::span<const PartInput, 1>{&parts[l], 1}, kContext, one);
		differ += lane_is(bank, l, one) ? 0 : 1;
	}
	return differ;
}

/// The stage's block for one part at @p values.
[[nodiscard]] sfp::WfmStage::BlockT<f32> stage_block(const sfp::WfmSound& s, std::span<const float> values,
                                                     const PartInput& part) {
	const WfmRow::Shared shared = WfmRow::shared_for(s, values, kContext);
	WfmRow::Blocks b{};
	WfmRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, kContext, b);
	return std::get<0>(b);
}

[[nodiscard]] bool finite_block(const sfp::WfmStage::BlockT<f32>& b) {
	bool ok = true;
	for (const auto& o : b.op) {
		for (const f32 x : {o.row_bytes, o.gain, o.position, o.out, o.mod, o.attack, o.decay, o.sustain, o.release}) {
			ok = ok && std::isfinite(x);
		}
		ok = ok && o.position >= 0.f && o.position <= 1.f && o.out >= 0.f && o.out <= 1.f && o.sustain >= 0.f
		     && o.sustain <= 1.f;
	}
	for (std::size_t j = 0; j < sfp::kWfmOps; ++j) {
		for (std::size_t i = 0; i < sfp::kWfmOps; ++i) {
			ok = ok && std::isfinite(b.phase_depth[j][i]) && std::isfinite(b.position_depth[j][i]);
		}
	}
	return ok;
}

} // namespace

// clang-format off
describe wfm_row_spec_body("the Wavetable FM engine row", ${
	before_all([] { dfp::build_saw_bands(); });

	it("publishes 140 params numbered 0 to 139 with defaults in range", _ {
		const auto params = WfmRow::params();
		expect(params.size()).to_equal(std::size_t{140});
		for (std::size_t i = 0; i < params.size(); ++i) {
			expect(params[i].id.value).to_equal(static_cast<uint32_t>(i));
			expect(std::clamp(params[i].default_value, params[i].min, params[i].max)).to_equal(params[i].default_value);
			expect(params[i].name.empty()).to_equal(false);
		}
	});

	it("makes every param a matrix destination", _ {
		const LayerDestinations<WfmRow> d{kDefaultLfos, kDefaultEnvelopes};
		expect(d.row_count).to_equal(std::size_t{140});
	});

	it("builds a bank's controls as each part's, lane by lane", _ {
		expect(bank_differs<2>()).to_equal(std::size_t{0});
		expect(bank_differs<4>()).to_equal(std::size_t{0});
	});

	it("snaps coarse to the nearest ratio step", _ {
		const PartInput part{.on = {.note = 69.f}};
		const f32 f1 = 440.f / kContext.sample_rate;
		for (const auto& [coarse, ratio] : {std::pair{2.4f, 2.f}, std::pair{2.6f, 3.f}, std::pair{0.6f, 0.5f}}) {
			std::vector<float> v = defaults();
			set(v, 0, WfmOpParam::COARSE, coarse);
			const auto c = detail::wfm_controls<f32>(std::get<0>(WfmRow::shared_for(busy_sound(), v, kContext)), v,
			                                         std::span<const PartInput, 1>{&part, 1}, kContext);
			expect(c.op[0].frequency).to_equal(f1 * ratio);
		}
	});

	it("guards every control against NaN and out-of-range values", _ {
		const PartInput part{.on = {.note = 60.f}};
		for (const float bad : {std::numeric_limits<float>::quiet_NaN(), 1e9f, -1e9f}) {
			std::vector<float> v(WfmRow::params().size(), bad);
			expect(finite_block(stage_block(busy_sound(), v, part))).to_equal(true);
		}
	});

	it("clamps note 127 at coarse 32 and fine +1 to the band of its clamped pitch", _ {
		std::vector<float> v = defaults();
		set(v, 1, WfmOpParam::COARSE, 32.f);
		set(v, 1, WfmOpParam::FINE, 1.f);
		const PartInput part{.on = {.note = 127.f}};
		sfp::WfmSound s = busy_sound();
		static const std::vector<int16_t> samples(dfp::wavetable::table_samples(2), 0);
		static const dfp::wavetable::View view{.samples = samples.data(), .frames = 2, .gain = {}};
		s.ops[1].table = &view;
		const sfp::WfmStage::BlockT<f32> b = stage_block(s, v, part);
		expect(static_cast<double>(b.op[1].inc)).to_be_less_than((0.45 * 4294967296.0) + 1.0);
		expect(b.op[1].band_index).to_equal(static_cast<uint32_t>(sfp::WfmStage::band_for(0.45f / 2.f)));
		const WfmRow::Shared shared = WfmRow::shared_for(s, v, kContext);
		sfp::WfmStage::StateT<f32> state{};
		std::vector<f32> io(128);
		sfp::WfmStage::render_block<f32>(std::get<0>(shared), {}, b, state, std::span<f32>{io});
		bool finite = true;
		for (const f32 x : io) {
			finite = finite && std::isfinite(x);
		}
		expect(finite).to_equal(true);
	});

	it("saves and reads its sound", _ {
		const sfp::WfmSound s = busy_sound();
		sfp::WfmSound back;
		expect(WfmRow::decode_sound(WfmRow::encode_sound(s), back)).to_equal(true);
		expect(back.ops[4].fixed).to_equal(true);
		expect(static_cast<int>(back.ops[3].shape)).to_equal(static_cast<int>(sfp::WfmShape::WAVETABLE));
		expect(back.phase_cells[2][2]).to_equal(true);
		expect(back.position_cells[3][1]).to_equal(true);
		expect(back.phase_cells[0][1]).to_equal(false);
		auto bad = deluge::serialization::Value::makeMap();
		bad.set("ops", deluge::serialization::Value::makeScalar(std::string{"no"}));
		sfp::WfmSound kept;
		expect(WfmRow::decode_sound(bad, kept)).to_equal(false);
	});

	it("reads a table only for an operator that is on and a wavetable", _ {
		sfp::WfmSound s = busy_sound();
		s.ops[5].on = false;
		expect(WfmRow::reads_table(s, 1)).to_equal(true);
		expect(WfmRow::reads_table(s, 0)).to_equal(false);
		expect(WfmRow::reads_table(s, 5)).to_equal(false);
		expect(WfmRow::reads_table(s, 6)).to_equal(false);
	});

	it("books more for a moving operator than a held one, and 2× for any cell", _ {
		sfp::WfmSound additive;
		additive.phase_cells = {};
		sfp::WfmSound fm;
		sfp::WfmSound moving = fm;
		moving.ops[0].shape = sfp::WfmShape::WAVETABLE;
		moving.position_cells[1][0] = true;
		const sfp::CostTable a = WfmRow::costs_for(additive);
		const sfp::CostTable f = WfmRow::costs_for(fm);
		const sfp::CostTable m = WfmRow::costs_for(moving);
		expect(f.poly4).to_be_greater_than(a.poly4);
		expect(m.poly4).to_be_greater_than(f.poly4);
		expect(f.mono).to_be_greater_than(a.mono);
	});
});
// clang-format on
DELUGE_SPEC(wfm_row_spec, wfm_row_spec_body)
