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
// The float instrument's resonator engine: an exciter into a per-voice FIR string, its lines in the pool's slots.
// A layer plays and its notes end, it saves and reads its kinds, refuses an unknown one, takes a cable onto its
// feedback, and an exciter edit reaches the next note while a ringing one carries on.

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/resonator_row.h"
#include "instruments/float/rows/warp_row.h"

#include "test_host.h"

#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;
namespace mf = deluge::synth::matrix_float;

using Resonant = FloatInstrument<TestHost, WarpRow, ResonatorRow>;

struct ResRig {
	explicit ResRig(const Resonant::State& state = {}) {
		std::ignore = inst.set_state(state);
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		inst.start_processing();
	}
	ResRig(const ResRig&) = delete;
	ResRig& operator=(const ResRig&) = delete;
	ResRig(ResRig&&) = delete;
	ResRig& operator=(ResRig&&) = delete;
	~ResRig() { inst.deactivate(); }
	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		plugin::ProcessOut out{.left = left, .right = right, .note_ends = &ends};
		return inst.process({.frames = kBlock, .events = events}, out);
	}
	TestHost host;
	Resonant inst;
};

[[nodiscard]] plugin::Event note_on(plugin::NoteId id, int16_t key) {
	return {.offset = 0, .body = plugin::NoteOn{.note_id = id, .key = key}};
}
[[nodiscard]] plugin::Event note_off(plugin::NoteId id) {
	return {.offset = 0, .body = plugin::NoteOff{.note_id = id, .key = plugin::kAnyKey}};
}
[[nodiscard]] Resonant::State resonator_state(const sfp::ResonatorSound& sound = {}) {
	Resonant::State s;
	s.layers[0].engine = sound;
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
describe float_resonator("the float instrument's resonator layers", ${
	it("plays a plucked note, and ends it after its release", _ {
		ResRig rig{resonator_state()};
		Script s;
		s[0] = {note_on(1, 57)};
		s[8] = {note_off(1)};
		const Run r = run(rig, s, 400);
		expect(finite(r.left)).to_equal(true);
		expect(peak(r.left, 0, 8 * kBlock)).to_be_greater_than(0.01f);
		expect(r.ends.size()).to_equal(std::size_t{1});
		expect(peak(r.left, r.left.size() - kBlock, r.left.size())).to_equal(0.f);
	});

	it("saves and reads its kinds", _ {
		Resonant::State st = resonator_state({.exciter = sfp::ExciterKind::MALLET});
		const auto value = Resonant::encode(st, {});
		expect(*deluge::serialization::text_of(value.find("layers")->items()[0].find("engine")))
		    .to_equal(std::string{"resonator"});
		Resonant::State back;
		expect(Resonant::decode(value, back, {}).has_value()).to_equal(true);
		expect(deluge::serialization::first_difference(Resonant::encode(back, {}), value)).to_equal(std::string{});
		expect(static_cast<int>(std::get<sfp::ResonatorSound>(back.layers[0].engine).exciter))
		    .to_equal(static_cast<int>(sfp::ExciterKind::MALLET));
	});

	it("refuses an exciter it doesn't know", _ {
		sfp::ResonatorSound sound;
		auto v = deluge::serialization::Value::makeMap();
		v.set("exciter", deluge::serialization::Value::makeScalar(std::string{"bellows"}));
		expect(ResonatorRow::decode_sound(v, sound)).to_equal(false);
	});

	it("modulates its feedback from a cable", _ {
		const auto played = [](bool cabled) {
			Resonant::State st = resonator_state();
			if (cabled) {
				auto& layer = st.layers[0];
				layer.cables[layer.cable_count++] =
				    mf::Cable{.source = mf::Source::VELOCITY, .target = static_cast<uint16_t>(kResonatorFeedback), .slot = 1};
			}
			ResRig rig{st};
			Script s;
			s[0] = {{.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kDepthParam + 1}, .value = -1.f}},
			        note_on(1, 57)};
			return run(rig, s, 40).left;
		};
		const std::vector<float> plain = played(false);
		const std::vector<float> cabled = played(true);
		// Feedback pulled down by the cable: the string has died away where the plain one still rings
		expect(peak(cabled, 32 * kBlock, 40 * kBlock)).to_be_less_than(peak(plain, 32 * kBlock, 40 * kBlock) * 0.5f);
	});

	it("plays the next note with the new exciter after an edit", _ {
		const auto played = [](bool edited) {
			ResRig rig{resonator_state(edited ? sfp::ResonatorSound{} : sfp::ResonatorSound{.exciter = sfp::ExciterKind::MALLET})};
			std::ignore = run(rig, {}, 2);
			if (edited) {
				std::ignore = rig.inst.set_state(resonator_state({.exciter = sfp::ExciterKind::MALLET}));
			}
			Script s;
			s[0] = {note_on(1, 57)};
			return run(rig, s, 6).left;
		};
		const std::vector<float> fresh = played(false);
		const std::vector<float> edited = played(true);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < fresh.size(); ++i) {
			differ += fresh[i] != edited[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("keeps a ringing note as it was across an exciter edit", _ {
		const auto played = [&](bool edited) {
			ResRig rig{resonator_state()};
			Script s;
			s[0] = {note_on(1, 57)};
			std::vector<float> out;
			for (std::size_t b = 0; b < 12; ++b) {
				if (edited && b == 4) {
					expect(rig.inst.set_state(resonator_state({.exciter = sfp::ExciterKind::MALLET}))).to_equal(true);
				}
				Script one;
				if (s.contains(b)) {
					one[0] = s[b];
				}
				const Run r = run(rig, one, 1);
				out.insert(out.end(), r.left.begin(), r.left.end());
			}
			return out;
		};
		const std::vector<float> plain = played(false);
		const std::vector<float> edited = played(true);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < plain.size(); ++i) {
			differ += plain[i] != edited[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(float_resonator)
