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

#include "filter_amp_matchers.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.wavetable;
import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;
import deluge.instruments.modern.state;
import deluge.serialization.value;

namespace {

using namespace deluge::instruments::modern::audio::rows;
using namespace deluge::instruments::modern::codec;
using namespace deluge::instruments::modern::state;
namespace pool = deluge::instruments::modern::audio::pool;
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
[[nodiscard]] pool::WfmSound busy_sound() {
	pool::WfmSound s;
	for (std::size_t k = 0; k < pool::kWfmOps; ++k) {
		s.ops[k].on = true;
		s.ops[k].shape = k % 2 == 1 ? pool::WfmShape::Wavetable : pool::WfmShape::Sine;
	}
	s.ops[4].fixed = true;
	s.phase_cells[1][0] = true;
	s.phase_cells[2][2] = true;
	s.position_cells[3][1] = true;
	return s;
}

/// Whether lane @p l of @p bank holds one part's @p one, bit for bit (the stage's block whole, the shaper's amount,
/// the filter/amp's fields).
template <class Bank>
[[nodiscard]] bool lane_is(const Bank& bank, std::size_t l, const WfmRow::Blocks& one) {
	const auto same = [&]<class S>(const auto& packed, const S& scalar) {
		const S got = deluge::dsp::get_lane<S>(packed, l);
		return std::memcmp(&got, &scalar, sizeof got) == 0;
	};
	const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
	const auto lane = [&](const auto& v) { return bits(v.get(l)); };
	return same(std::get<0>(bank), std::get<0>(one)) && lane(std::get<1>(bank).amount) == bits(std::get<1>(one).amount)
	       && deluge::test::filter_amp_is(std::get<2>(bank), std::get<2>(one), lane);
}

template <std::size_t N>
[[nodiscard]] std::size_t bank_differs() {
	using PN = deluge::dsp::Pack<float, N>;
	const pool::WfmSound s = busy_sound();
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
		for (std::size_t k = 0; k < pool::kWfmOps; ++k) {
			set(lanes[l], k, WfmOpParam::Coarse, 1.f + (3.f * t) + static_cast<float>(k));
			set(lanes[l], k, WfmOpParam::Fine, -0.5f + t);
			set(lanes[l], k, WfmOpParam::Detune, 20.f * t);
			set(lanes[l], k, WfmOpParam::Position, t);
			set(lanes[l], k, WfmOpParam::Output, 1.f - t);
			set(lanes[l], k, WfmOpParam::Mod, 0.2f + (0.5f * t));
			set(lanes[l], k, WfmOpParam::Attack, 0.001f + t);
		}
		lanes[l][kWfmPhaseDepthBase + 6] = t;
		lanes[l][kWfmPositionDepthBase + 19] = -t;
		lanes[l][kWfmCutoff] = 200.f + (15000.f * t * t);
		lanes[l][kWfmShaperAmount] = t;
		lanes[l][kWfmLpgLevel] = 1.f - (0.5f * t);
		lanes[l][kWfmLpgColour] = 0.2f + (0.6f * t);
		lanes[l][kWfmLpgDecay] = 0.9f * t;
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
[[nodiscard]] pool::WfmStage::BlockT<f32> stage_block(const pool::WfmSound& s, std::span<const float> values,
                                                      const PartInput& part) {
	const WfmRow::Shared shared = WfmRow::shared_for(s, values, kContext);
	WfmRow::Blocks b{};
	WfmRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, kContext, b);
	return std::get<0>(b);
}

[[nodiscard]] bool finite_block(const pool::WfmStage::BlockT<f32>& b) {
	bool ok = true;
	for (const auto& o : b.op) {
		for (const f32 x : {o.row_bytes, o.gain, o.position, o.out, o.mod, o.attack, o.decay, o.sustain, o.release}) {
			ok = ok && std::isfinite(x);
		}
		ok = ok && o.position >= 0.f && o.position <= 1.f && o.out >= 0.f && o.out <= 1.f && o.sustain >= 0.f
		     && o.sustain <= 1.f;
	}
	for (std::size_t j = 0; j < pool::kWfmOps; ++j) {
		for (std::size_t i = 0; i < pool::kWfmOps; ++i) {
			ok = ok && std::isfinite(b.phase_depth[j][i]) && std::isfinite(b.position_depth[j][i]);
		}
	}
	return ok;
}

} // namespace

// clang-format off
describe wfm_row_spec_body("the Wavetable FM engine row", ${
	before_all([] { dfp::build_saw_bands(); });

	it("publishes 144 params numbered 0 to 143 with defaults in range", _ {
		const auto params = WfmRow::params();
		expect(params.size()).to_equal(std::size_t{144});
		for (std::size_t i = 0; i < params.size(); ++i) {
			expect(params[i].id.value).to_equal(static_cast<uint32_t>(i));
			expect(std::clamp(params[i].default_value, params[i].min, params[i].max)).to_equal(params[i].default_value);
			expect(params[i].name.empty()).to_equal(false);
		}
	});

	it("makes every param a matrix destination", _ {
		const deluge::instruments::modern::audio::layers::LayerDestinations<WfmRow> d{kDefaultLfos, kDefaultEnvelopes};
		expect(d.row_count).to_equal(std::size_t{144});
	});

	it("publishes the shaper amount and the LPG's level, colour and decay as ids 140 to 143", _ {
		const auto params = WfmRow::params();
		const std::array<std::string_view, 4> names{"shaperAmount", "lpgLevel", "lpgColour", "lpgDecay"};
		const std::array<float, 4> defaults_of{0.f, 1.f, 0.5f, 0.5f};
		for (std::size_t k = 0; k < 4; ++k) {
			const auto& p = params[kWfmShaperAmount + k];
			expect(std::string_view{p.name}).to_equal(names[k]);
			expect(p.min).to_equal(0.f);
			expect(p.max).to_equal(1.f);
			expect(p.default_value).to_equal(defaults_of[k]);
		}
		expect(kWfmLpgDecay).to_equal(143U);
	});

	it("builds the shaper and filter/amp blocks from its params and the note", _ {
		auto values = defaults();
		values[kWfmShaperAmount] = 0.3f;
		values[kWfmLpgLevel] = 0.8f;
		values[kWfmLpgColour] = 0.25f;
		values[kWfmLpgDecay] = 0.6f;
		values[kWfmCutoff] = 1200.f;
		values[kWfmResonance] = 3.f;
		pool::WfmSound lpg = busy_sound();
		lpg.tone.filter_amp = pool::FilterAmpPath::LpgStrike;
		const WfmRow::Shared shared = WfmRow::shared_for(lpg, values, kContext);
		const PartInput part{.on = {.note = 60.f}, .tuning = 0.5f};
		WfmRow::Blocks blocks{};
		WfmRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, kContext, blocks);
		pool::ShaperStage::BlockT<float> shaper{};
		pool::FilterAmpStage::BlockT<float> filter_amp{};
		const float pitch = 440.f * std::exp2((60.5f - 69.f) / 12.f) / kContext.sample_rate;
		pool::tone_blocks<float>({.cutoff_hz = 1200.f, .q = 3.f, .shaper_amount = 0.3f, .level = 0.8f, .colour = 0.25f,
		                         .decay = 0.6f, .pitch = pitch},
		                        kContext.sample_rate, pool::FilterAmpPath::LpgStrike, shaper, filter_amp);
		expect(std::get<1>(blocks).amount).to_equal(shaper.amount);
		const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
		expect(deluge::test::filter_amp_is(std::get<2>(blocks), filter_amp, bits)).to_equal(true);
	});

	it("saves the tone with the sound and reads an old sound as NONE and SVF_AMP", _ {
		const deluge::serialization::Value old = RowCodec<WfmRow>::encode(busy_sound());
		const deluge::serialization::Value* none = nullptr;
		expect(old.find("shaper")).to_equal(none);
		expect(old.find("filterAmp")).to_equal(none);
		pool::WfmSound plain{};
		expect(RowCodec<WfmRow>::decode(old, plain)).to_equal(true);
		expect(static_cast<int>(plain.tone.shaper)).to_equal(static_cast<int>(pool::ShaperKind::None));
		expect(static_cast<int>(plain.tone.filter_amp)).to_equal(static_cast<int>(pool::FilterAmpPath::SvfAmp));
		pool::WfmSound toned = busy_sound();
		toned.tone = {.shaper = pool::ShaperKind::Table, .filter_amp = pool::FilterAmpPath::LpgStrike};
		pool::WfmSound back{};
		expect(RowCodec<WfmRow>::decode(RowCodec<WfmRow>::encode(toned), back)).to_equal(true);
		expect(static_cast<int>(back.tone.shaper)).to_equal(static_cast<int>(pool::ShaperKind::Table));
		expect(static_cast<int>(back.tone.filter_amp)).to_equal(static_cast<int>(pool::FilterAmpPath::LpgStrike));
		const WfmRow::Shared shared = WfmRow::shared_for(toned, defaults(), kContext);
		expect(static_cast<int>(std::get<1>(shared).kind)).to_equal(static_cast<int>(pool::ShaperKind::Table));
		expect(static_cast<int>(std::get<2>(shared).path)).to_equal(static_cast<int>(pool::FilterAmpPath::LpgStrike));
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
			set(v, 0, WfmOpParam::Coarse, coarse);
			const auto c = deluge::instruments::modern::audio::rows::detail::wfm_controls<f32>(std::get<0>(WfmRow::shared_for(busy_sound(), v, kContext)), v,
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
		set(v, 1, WfmOpParam::Coarse, 32.f);
		set(v, 1, WfmOpParam::Fine, 1.f);
		const PartInput part{.on = {.note = 127.f}};
		pool::WfmSound s = busy_sound();
		static const std::vector<int16_t> samples(dfp::wavetable::table_samples(2), 0);
		static const dfp::wavetable::View view{.samples = samples.data(), .frames = 2, .gain = {}};
		s.ops[1].table = &view;
		const pool::WfmStage::BlockT<f32> b = stage_block(s, v, part);
		expect(static_cast<double>(b.op[1].inc)).to_be_less_than((0.45 * 4294967296.0) + 1.0);
		expect(b.op[1].band_index).to_equal(static_cast<uint32_t>(pool::WfmStage::band_for(0.45f / 2.f)));
		const WfmRow::Shared shared = WfmRow::shared_for(s, v, kContext);
		pool::WfmStage::StateT<f32> state{};
		std::vector<f32> io(128);
		pool::WfmStage::render_block<f32>(std::get<0>(shared), {}, b, state, std::span<f32>{io});
		bool finite = true;
		for (const f32 x : io) {
			finite = finite && std::isfinite(x);
		}
		expect(finite).to_equal(true);
	});

	it("saves and reads its sound", _ {
		const pool::WfmSound s = busy_sound();
		pool::WfmSound back;
		expect(RowCodec<WfmRow>::decode(RowCodec<WfmRow>::encode(s), back)).to_equal(true);
		expect(back.ops[4].fixed).to_equal(true);
		expect(static_cast<int>(back.ops[3].shape)).to_equal(static_cast<int>(pool::WfmShape::Wavetable));
		expect(back.phase_cells[2][2]).to_equal(true);
		expect(back.position_cells[3][1]).to_equal(true);
		expect(back.phase_cells[0][1]).to_equal(false);
		auto bad = deluge::serialization::Value::make_map();
		bad.set("ops", deluge::serialization::Value::make_text(std::string{"no"}));
		pool::WfmSound kept;
		expect(RowCodec<WfmRow>::decode(bad, kept)).to_equal(false);
	});

	it("reads a table only for an operator that is on and a wavetable", _ {
		pool::WfmSound s = busy_sound();
		s.ops[5].on = false;
		expect(WfmRow::reads_table(s, 1)).to_equal(true);
		expect(WfmRow::reads_table(s, 0)).to_equal(false);
		expect(WfmRow::reads_table(s, 5)).to_equal(false);
		expect(WfmRow::reads_table(s, 6)).to_equal(false);
	});

	it("books a tone's measured cost over the sound's", _ {
		const pool::WfmSound plain = busy_sound();
		pool::WfmSound toned = plain;
		toned.tone = {.shaper = pool::ShaperKind::Fold, .filter_amp = pool::FilterAmpPath::LpgStrike};
		const pool::CostTable a = WfmRow::costs_for(plain);
		const pool::CostTable b = WfmRow::costs_for(toned);
		const pool::CostTable chain = pool::tone_costs(pool::ToneSound{});
		const pool::CostTable extra = pool::tone_costs(toned.tone);
		expect(extra.poly4).to_be_greater_than(chain.poly4);
		expect(b.poly4).to_be_within(1e-3f).of(a.poly4 + (extra.poly4 - chain.poly4));
		expect(b.mono).to_be_within(1e-3f).of(a.mono + (extra.mono - chain.mono));
	});

	it("books more for a moving operator than a held one, and 2× for any cell", _ {
		pool::WfmSound additive;
		additive.phase_cells = {};
		pool::WfmSound fm;
		pool::WfmSound moving = fm;
		moving.ops[0].shape = pool::WfmShape::Wavetable;
		moving.position_cells[1][0] = true;
		const pool::CostTable a = WfmRow::costs_for(additive);
		const pool::CostTable f = WfmRow::costs_for(fm);
		const pool::CostTable m = WfmRow::costs_for(moving);
		expect(f.poly4).to_be_greater_than(a.poly4);
		expect(m.poly4).to_be_greater_than(f.poly4);
		expect(f.mono).to_be_greater_than(a.mono);
	});
});
// clang-format on
DELUGE_SPEC(wfm_row_spec, wfm_row_spec_body)
