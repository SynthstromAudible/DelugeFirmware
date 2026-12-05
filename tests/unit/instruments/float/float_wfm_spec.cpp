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

// The float instrument with the Wavetable FM row beside warp: a wfm layer plays, leases a table per wavetable
// operator, publishes its params, saves and reads, takes a cable onto a grid depth, and gives a warp layer back as it
// was.

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "instruments/float/rows/wfm_row.h"

#include "test_host.h"

#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "float_wavetable_tables.h"

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;
namespace warp = deluge::dsp::fp::warp;
namespace mf = deluge::synth::matrix_float;

using WarpWfm = FloatInstrument<TestHost, WarpRow, WfmRow>;

/// The direct path over the warp and wfm rows.
struct WfmRig {
	explicit WfmRig(const WarpWfm::State& state = {}) {
		std::ignore = inst.set_state(state);
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		inst.start_processing();
	}
	WfmRig(const WfmRig&) = delete;
	WfmRig& operator=(const WfmRig&) = delete;
	WfmRig(WfmRig&&) = delete;
	WfmRig& operator=(WfmRig&&) = delete;
	~WfmRig() { inst.deactivate(); }
	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		plugin::ProcessOut out{.left = left, .right = right, .note_ends = &ends};
		return inst.process({.frames = kBlock, .events = events}, out);
	}
	TestHost host;
	WarpWfm inst;
};

[[nodiscard]] plugin::Event note_on(plugin::NoteId id, int16_t key) {
	return {.offset = 0, .body = plugin::NoteOn{.note_id = id, .key = key}};
}

[[nodiscard]] plugin::Event param(uint32_t id, float value) {
	return {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{id}, .value = value}};
}

/// A wfm layer of @p sound.
[[nodiscard]] WarpWfm::State wfm_state(const sfp::WfmSound& sound = {}) {
	WarpWfm::State s;
	s.layers[0].engine = sound;
	return s;
}

/// A warp layer, osc 1 a wavetable on "WT/W.wav".
[[nodiscard]] WarpWfm::State warp_state() {
	WarpWfm::State s;
	sfp::WarpSound sound;
	sound.osc[0].shape = warp::Shape::WAVETABLE;
	s.layers[0].engine = sound;
	s.layers[0].wavetables[0].set("WT/W.wav");
	return s;
}

/// Every operator a wavetable on "WT/T<k>.wav".
[[nodiscard]] WarpWfm::State six_tables() {
	sfp::WfmSound sound;
	for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
		sound.ops[k].on = true;
		sound.ops[k].shape = sfp::WfmShape::WAVETABLE;
	}
	WarpWfm::State s = wfm_state(sound);
	for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
		s.layers[0].wavetables[k].set("WT/T" + std::to_string(k) + ".wav");
	}
	return s;
}

[[nodiscard]] bool finite(const std::vector<float>& x) {
	for (const float v : x) {
		if (!std::isfinite(v)) {
			return false;
		}
	}
	return true;
}

} // namespace

// clang-format off
describe float_wfm("the float instrument's Wavetable FM layers", ${
	it("plays a note on a wfm layer", _ {
		WfmRig rig{wfm_state()};
		Script s;
		s[0] = {param(kWfmPhaseDepthBase + 6, 0.5f), note_on(1, 60)};
		const Run r = run(rig, s, 8);
		expect(finite(r.left)).to_equal(true);
		expect(peak(r.left, 0, r.left.size())).to_be_greater_than(0.01f);
	});

	it("leases a table for each wavetable operator, six at most", _ {
		WfmRig rig{six_tables()};
		expect(rig.host.leases.size()).to_equal(std::size_t{6});
		expect(rig.host.leases.begin()->second).to_equal(std::string{"WT/T0.wav"});
	});

	it("frees the wfm layer's leases and keeps the warp save unchanged when the layer goes back to warp", _ {
		const WarpWfm::State original = warp_state();
		const auto saved = WarpWfm::encode(original, {});
		WfmRig rig{original};
		expect(rig.inst.set_state(six_tables())).to_equal(true);
		std::ignore = run(rig, {}, 1);
		expect(rig.inst.set_state(original)).to_equal(true);
		std::ignore = run(rig, {}, 1);
		// A third state frees the retired generations: the wfm one's six leases go back
		expect(rig.inst.set_state(original)).to_equal(true);
		std::ignore = run(rig, {}, 1);
		std::size_t wfm_leases = 0;
		for (const auto& [handle, path] : rig.host.leases) {
			wfm_leases += path.starts_with("WT/T") ? 1 : 0;
		}
		expect(wfm_leases).to_equal(std::size_t{0});
		std::size_t freed = 0;
		for (const std::string& path : rig.host.released) {
			freed += path.starts_with("WT/T") ? 1 : 0;
		}
		expect(freed).to_equal(std::size_t{6});
		expect(deluge::serialization::first_difference(WarpWfm::encode(original, {}), saved)).to_equal(std::string{});
	});

	it("saves and reads a wfm layer", _ {
		WarpWfm::State st = six_tables();
		std::get<sfp::WfmSound>(st.layers[0].engine).position_cells[2][3] = true;
		const auto value = WarpWfm::encode(st, {});
		expect(*deluge::serialization::text_of(value.find("layers")->items()[0].find("engine")))
		    .to_equal(std::string{"wfm"});
		WarpWfm::State back;
		expect(WarpWfm::decode(value, back, {}).has_value()).to_equal(true);
		expect(deluge::serialization::first_difference(WarpWfm::encode(back, {}), value)).to_equal(std::string{});
		expect(std::get<sfp::WfmSound>(back.layers[0].engine).position_cells[2][3]).to_equal(true);
		expect(std::string{back.layers[0].wavetables[5].view()}).to_equal(std::string{"WT/T5.wav"});
	});

	it("publishes a wfm layer's 140 params", _ {
		WfmRig rig{wfm_state()};
		std::size_t row = 0;
		for (const plugin::FloatParam& p : rig.inst.params()) {
			row += p.id.value < kMaxRowParams ? 1 : 0;
		}
		expect(row).to_equal(std::size_t{140});
	});

	it("modulates a grid depth from a cable", _ {
		const auto played = [](bool cabled) {
			WarpWfm::State st = wfm_state();
			if (cabled) {
				auto& layer = st.layers[0];
				layer.cables[layer.cable_count++] = mf::Cable{.source = mf::Source::VELOCITY,
				                                              .target = static_cast<uint16_t>(kWfmPhaseDepthBase + 6),
				                                              .slot = 1};
			}
			WfmRig rig{st};
			Script s;
			s[0] = {param(kDepthParam + 1, 1.f), note_on(1, 60)};
			return run(rig, s, 6).left;
		};
		const std::vector<float> plain = played(false);
		const std::vector<float> cabled = played(true);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < plain.size(); ++i) {
			differ += plain[i] != cabled[i] ? 1 : 0;
		}
		expect(differ).to_be_greater_than(std::size_t{100});
	});
});
// clang-format on

CPPSPEC_SPEC(float_wfm)
