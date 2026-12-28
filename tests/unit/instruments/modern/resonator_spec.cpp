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
// The modern instrument's resonator engine: an exciter into a per-voice FIR string, its lines in the pool's slots.
// A layer plays and its notes end, it saves and reads its kinds, refuses an unknown one, takes a cable onto its
// feedback, and an exciter edit reaches the next note while a ringing one carries on.

#include "plugin/types/float_param.h"

#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "serialization/tree.h"
#include "test_host.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>

import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;
import deluge.instruments.modern.instrument;
import deluge.instruments.modern.state;

namespace {
using deluge::instruments::modern::codec::RowCodec;

using namespace spec_modern;
namespace pool = deluge::instruments::modern::audio::pool;
namespace matrix = deluge::instruments::modern::audio::matrix;

using Resonant = Instrument<TestHost, WarpRow, ResonatorRow>;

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
[[nodiscard]] plugin::Event setting(uint32_t id, float value) {
	return {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{id}, .value = value}};
}
[[nodiscard]] Resonant::State resonator_state(const pool::ResonatorSound& sound = {}) {
	Resonant::State s;
	s.layers[0].engine = sound;
	return s;
}
/// The magnitude of @p y's component at @p f cycles a sample over [from, from + n), Hann-windowed.
[[nodiscard]] double bin(const std::vector<float>& y, std::size_t from, std::size_t n, double f) {
	double re = 0.0;
	double im = 0.0;
	for (std::size_t k = 0; k < n; ++k) {
		const double w =
		    0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n)));
		const double a = 2.0 * std::numbers::pi * f * static_cast<double>(k);
		re += w * y[from + k] * std::cos(a);
		im -= w * y[from + k] * std::sin(a);
	}
	return std::hypot(re, im);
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
describe resonator("the modern instrument's resonator layers", ${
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
		Resonant::State st = resonator_state({.exciter = pool::ExciterKind::Mallet});
		const auto value = Resonant::encode(st, {});
		expect(*deluge::serialization::text_of(value.find("layers")->items()[0].find("engine")))
		    .to_equal(std::string{"resonator"});
		Resonant::State back;
		expect(Resonant::decode(value, back, {}).has_value()).to_equal(true);
		expect(deluge::serialization::first_difference(Resonant::encode(back, {}), value)).to_equal(std::string{});
		expect(static_cast<int>(std::get<pool::ResonatorSound>(back.layers[0].engine).exciter))
		    .to_equal(static_cast<int>(pool::ExciterKind::Mallet));
	});

	it("refuses an exciter it doesn't know", _ {
		pool::ResonatorSound sound;
		auto v = deluge::serialization::Value::make_map();
		v.set("exciter", deluge::serialization::Value::make_text(std::string{"bellows"}));
		expect(RowCodec<ResonatorRow>::decode(v, sound)).to_equal(false);
	});

	it("publishes the macros by id", _ {
		const std::array<std::string_view, 14> names{"exciterLevel", "exciterShape", "decay",        "brightness",
		                                             "position",     "structure",    "character",    "releaseDamping",
		                                             "cutoff",       "resonance",    "shaperAmount", "lpgLevel",
		                                             "lpgColour",    "lpgDecay"};
		const auto params = ResonatorRow::params();
		for (std::size_t k = 0; k < names.size(); ++k) {
			expect(params[k].id.value).to_equal(static_cast<uint32_t>(k));
			expect(std::string{params[k].name}).to_equal(std::string{names[k]});
		}
		const plugin::FloatParam& decay = params[kResonatorDecay];
		expect(decay.min).to_equal(0.05f);
		expect(decay.max).to_equal(30.f);
		expect(decay.default_value).to_equal(2.f);
		expect(static_cast<int>(decay.space)).to_equal(static_cast<int>(plugin::ModSpace::Log));
		expect(params[kResonatorPosition].default_value).to_equal(0.3f);
		expect(params[kResonatorStructure].default_value).to_equal(0.4f); // marimba, the Modal design
		expect(params[kResonatorCharacter].default_value).to_equal(0.5f);
	});

	it("saves the kinds as their new words", _ {
		const auto value = RowCodec<ResonatorRow>::encode({.exciter = pool::ExciterKind::Mallet, .resonator = pool::ResonatorKind::String});
		expect(*deluge::serialization::text_of(value.find("exciter"))).to_equal(std::string{"mallet"});
		expect(*deluge::serialization::text_of(value.find("resonator"))).to_equal(std::string{"string"});
		for (const pool::ExciterKind kind : {pool::ExciterKind::Noise, pool::ExciterKind::Grains}) {
			pool::ResonatorSound back{.exciter = pool::ExciterKind::Mallet};
			expect(RowCodec<ResonatorRow>::decode(RowCodec<ResonatorRow>::encode({.exciter = kind}), back)).to_equal(true);
			expect(static_cast<int>(back.exciter)).to_equal(static_cast<int>(kind));
		}
		expect(*deluge::serialization::text_of(RowCodec<ResonatorRow>::encode({.exciter = pool::ExciterKind::Noise}).find("exciter")))
		    .to_equal(std::string{"noise"});
		expect(*deluge::serialization::text_of(RowCodec<ResonatorRow>::encode({.exciter = pool::ExciterKind::Grains}).find("exciter")))
		    .to_equal(std::string{"grains"});
	});

	it("refuses the old words", _ {
		for (const auto& [key, word] : {std::pair{"exciter", "burst"}, std::pair{"exciter", "particles"},
		                                std::pair{"resonator", "firString"}}) {
			pool::ResonatorSound sound;
			auto v = deluge::serialization::Value::make_map();
			v.set(key, deluge::serialization::Value::make_text(std::string{word}));
			expect(RowCodec<ResonatorRow>::decode(v, sound)).to_equal(false);
		}
	});

	it("rings the same time at two pitches through the engine", _ {
		const auto fall = [](int16_t key) {
			ResRig rig{resonator_state()};
			Script s;
			s[0] = {{.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kResonatorDecay}, .value = 1.f}},
			        {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kResonatorBrightness}, .value = 1.f}},
			        {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kResonatorPosition}, .value = 0.f}},
			        note_on(1, key)};
			const std::vector<float> y = run(rig, s, 260).left; // 64-sample blocks: past 2048 + 11025 + 2048
			const double f = 440.0 * std::exp2((key - 69.0) / 12.0) / 44100.0;
			return 20.0 * std::log10(bin(y, 2048, 2048, f) / bin(y, 2048 + 11025, 2048, f));
		};
		const double low = fall(45);
		const double high = fall(69);
		to_be_at_most(expect(std::fabs(low - high) / high), 0.1);
	});

	it("modulates its decay from a cable", _ {
		const auto played = [](bool cabled) {
			Resonant::State st = resonator_state();
			if (cabled) {
				auto& layer = st.layers[0];
				layer.cables[layer.cable_count++] =
				    matrix::Cable{.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(kResonatorDecay), .slot = 1};
			}
			ResRig rig{st};
			Script s;
			s[0] = {{.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kDepthParam + 1}, .value = -1.f}},
			        note_on(1, 57)};
			return run(rig, s, 40).left;
		};
		const std::vector<float> plain = played(false);
		const std::vector<float> cabled = played(true);
		// Decay pulled down by the cable: the string has died away where the plain one still rings
		expect(peak(cabled, 32 * kBlock, 40 * kBlock)).to_be_less_than(peak(plain, 32 * kBlock, 40 * kBlock) * 0.5f);
	});

	it("plays the next note with the new exciter after an edit", _ {
		const auto played = [](bool edited) {
			ResRig rig{resonator_state(edited ? pool::ResonatorSound{} : pool::ResonatorSound{.exciter = pool::ExciterKind::Mallet})};
			std::ignore = run(rig, {}, 2);
			if (edited) {
				std::ignore = rig.inst.set_state(resonator_state({.exciter = pool::ExciterKind::Mallet}));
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

	it("plays the next note with the exciter a setting param chose", _ {
		ResRig edited{resonator_state()};
		Script set;
		set[0] = {setting(kResonatorExciter, 1.f)};
		std::ignore = run(edited, set, 2);
		expect(edited.host.main_requests).to_be_greater_than(0U);
		edited.inst.on_main_thread();
		expect(edited.inst.value(plugin::ParamId{kResonatorExciter})).to_equal(1.f);
		expect(static_cast<int>(std::get<pool::ResonatorSound>(edited.inst.state().layers[0].engine).exciter))
		    .to_equal(static_cast<int>(pool::ExciterKind::Mallet));
		ResRig fresh{resonator_state({.exciter = pool::ExciterKind::Mallet})};
		std::ignore = run(fresh, {}, 2);
		Script s;
		s[0] = {note_on(1, 57)};
		const std::vector<float> a = run(edited, s, 6).left;
		const std::vector<float> b = run(fresh, s, 6).left;
		std::size_t differ = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			differ += a[i] != b[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("keeps a ringing note's exciter across the setting edit", _ {
		const auto played = [](bool edit) {
			ResRig rig{resonator_state()};
			Script s;
			s[0] = {note_on(1, 57)};
			if (edit) {
				s[2] = {setting(kResonatorExciter, 2.f)};
			}
			std::vector<float> out = run(rig, s, 3).left;
			rig.inst.on_main_thread();
			const std::vector<float> more = run(rig, {}, 8).left;
			out.insert(out.end(), more.begin(), more.end());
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

	it("rounds and clamps a setting value, and ignores one not a number", _ {
		ResRig rig{resonator_state()};
		for (const auto& [sent, kept] : {std::pair{1.4f, 1.f}, std::pair{-3.f, 0.f}, std::pair{7.f, 3.f},
		                                 std::pair{std::nanf(""), 3.f}}) { // 3: the top step, Bow
			Script s;
			s[0] = {setting(kResonatorExciter, sent)};
			std::ignore = run(rig, s, 1);
			rig.inst.on_main_thread();
			expect(rig.inst.value(plugin::ParamId{kResonatorExciter})).to_equal(kept);
			expect(static_cast<float>(std::get<pool::ResonatorSound>(rig.inst.state().layers[0].engine).exciter))
			    .to_equal(kept);
		}
	});

	it("applies a setting edit to the state still pending", _ {
		ResRig rig{resonator_state()};
		std::ignore = run(rig, {}, 1);
		Resonant::State next = resonator_state();
		next.layers[0].polyphony = 5;
		expect(rig.inst.set_state(next)).to_equal(true); // handed over, not yet taken: no block since
		const std::array<plugin::Event, 1> events{setting(kResonatorExciter, 2.f)};
		plugin::ProcessOut out{};
		std::ignore = rig.inst.process({.frames = 0, .events = events}, out);
		rig.inst.on_main_thread();
		expect(static_cast<int>(rig.inst.state().layers[0].polyphony)).to_equal(5);
		expect(static_cast<int>(std::get<pool::ResonatorSound>(rig.inst.state().layers[0].engine).exciter))
		    .to_equal(static_cast<int>(pool::ExciterKind::Grains));
	});

	it("applies a setting edit made while inactive to the sound the host loaded", _ {
		auto inst = std::make_unique<Resonant>(); // a fresh instance's layer plays warp, the first row
		expect(inst->set_state(resonator_state())).to_equal(true);
		const std::array<plugin::Event, 1> events{setting(kResonatorExciter, 1.f)};
		plugin::ProcessOut out{};
		std::ignore = inst->process({.frames = 0, .events = events}, out);
		expect(static_cast<int>(std::get<pool::ResonatorSound>(inst->state().layers[0].engine).exciter))
		    .to_equal(static_cast<int>(pool::ExciterKind::Mallet));
	});

	it("applies a setting edit to a resonator state not yet taken over a warp one", _ {
		ResRig rig{Resonant::State{}};
		std::ignore = run(rig, {}, 1);
		expect(rig.inst.set_state(resonator_state())).to_equal(true);
		const std::array<plugin::Event, 1> events{setting(kResonatorExciter, 2.f)};
		plugin::ProcessOut out{};
		std::ignore = rig.inst.process({.frames = 0, .events = events}, out);
		rig.inst.on_main_thread();
		expect(static_cast<int>(std::get<pool::ResonatorSound>(rig.inst.state().layers[0].engine).exciter))
		    .to_equal(static_cast<int>(pool::ExciterKind::Grains));
	});

	it("lets a state the host loads win over a setting edit taken before it", _ {
		ResRig rig{resonator_state()};
		Script s;
		s[0] = {setting(kResonatorExciter, 1.f)};
		std::ignore = run(rig, s, 1);
		expect(rig.inst.set_state(resonator_state({.exciter = pool::ExciterKind::Grains}))).to_equal(true);
		rig.inst.on_main_thread();
		expect(static_cast<int>(std::get<pool::ResonatorSound>(rig.inst.state().layers[0].engine).exciter))
		    .to_equal(static_cast<int>(pool::ExciterKind::Grains));
	});

	it("refuses a cable onto a setting", _ {
		ResRig rig{resonator_state()};
		Resonant::State st = resonator_state();
		auto& layer = st.layers[0];
		layer.cables[layer.cable_count++] =
		    matrix::Cable{.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(kResonatorExciter), .slot = 1};
		expect(rig.inst.set_state(st)).to_equal(false);
	});

	it("publishes its kinds as named, unautomated settings", _ {
		const auto params = ResonatorRow::params();
		expect(params.size()).to_equal(std::size_t{16});
		const plugin::FloatParam& exciter = params[kResonatorExciter];
		expect(std::string{exciter.name}).to_equal(std::string{"exciter"});
		expect(exciter.max).to_equal(3.f);
		expect(exciter.flags.has(plugin::ParamFlag::Setting)).to_equal(true);
		expect(exciter.flags.has(plugin::ParamFlag::Enum)).to_equal(true);
		expect(std::string{exciter.choices[2]}).to_equal(std::string{"Grains"});
		const plugin::FloatParam& resonator = params[kResonatorResonator];
		expect(std::string{resonator.name}).to_equal(std::string{"resonator"});
		expect(std::string{resonator.choices[0]}).to_equal(std::string{"String"});
	});

	it("publishes Modal as the resonator's second step", _ {
		const plugin::FloatParam& resonator = ResonatorRow::params()[kResonatorResonator];
		expect(resonator.max).to_equal(3.f); // Bowed and Body came after
		expect(std::string{resonator.choices[1]}).to_equal(std::string{"Modal"});
		expect(ResonatorRow::params()[kResonatorStructure].default_value).to_equal(0.4f);
	});

	it("saves Modal as its word", _ {
		const auto value = RowCodec<ResonatorRow>::encode({.resonator = pool::ResonatorKind::Modal});
		expect(*deluge::serialization::text_of(value.find("resonator"))).to_equal(std::string{"modal"});
		pool::ResonatorSound back;
		expect(RowCodec<ResonatorRow>::decode(value, back)).to_equal(true);
		expect(static_cast<int>(back.resonator)).to_equal(static_cast<int>(pool::ResonatorKind::Modal));
	});

	it("plays the next note as Modal after the setting", _ {
		ResRig edited{resonator_state()};
		Script set;
		set[0] = {setting(kResonatorResonator, 1.f)};
		std::ignore = run(edited, set, 2);
		edited.inst.on_main_thread();
		ResRig fresh{resonator_state({.resonator = pool::ResonatorKind::Modal})};
		std::ignore = run(fresh, {}, 2);
		Script s;
		s[0] = {note_on(1, 57)};
		const std::vector<float> a = run(edited, s, 8).left;
		const std::vector<float> b = run(fresh, s, 8).left;
		std::size_t differ = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			differ += a[i] != b[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		expect(peak(a, 0, a.size())).to_be_greater_than(0.001f);
	});

	it("fades a ringing String note when the resonator turns Modal", _ {
		ResRig rig{resonator_state()};
		Script s;
		s[0] = {note_on(1, 57)};
		s[6] = {setting(kResonatorResonator, 1.f)};
		const std::vector<float> before = run(rig, s, 8).left;
		rig.inst.on_main_thread(); // the new pool, taken at the next block
		const std::vector<float> after = run(rig, {}, 6).left;
		const float ringing = peak(before, 4 * kBlock, 8 * kBlock);
		expect(ringing).to_be_greater_than(0.001f);
		to_be_at_most(expect(peak(after, 0, after.size())), ringing * 1.122f); // no click: at most 1 dB over
		expect(peak(after, 2 * kBlock, after.size())).to_equal(0.f);           // gone within two blocks
	});

	it("books the Modal costs for a Modal sound", _ {
		const pool::ResonatorSound modal{.resonator = pool::ResonatorKind::Modal};
		const pool::CostTable want = pool::kResonatorModalCosts + pool::tone_costs(modal.tone);
		expect(ResonatorRow::costs_for(modal).mono).to_equal(want.mono);
		expect(ResonatorRow::costs_for(modal).poly4).to_equal(want.poly4);
	});

	it("publishes Bow and Bowed as steps", _ {
		const plugin::FloatParam& exciter = ResonatorRow::params()[kResonatorExciter];
		expect(exciter.max).to_equal(3.f);
		expect(std::string{exciter.choices[3]}).to_equal(std::string{"Bow"});
		const plugin::FloatParam& resonator = ResonatorRow::params()[kResonatorResonator];
		expect(resonator.max).to_equal(3.f); // Body came after
		expect(std::string{resonator.choices[2]}).to_equal(std::string{"Bowed"});
	});

	it("saves Bow and Bowed as their words", _ {
		const auto value =
		    RowCodec<ResonatorRow>::encode({.exciter = pool::ExciterKind::Bow, .resonator = pool::ResonatorKind::Bowed});
		expect(*deluge::serialization::text_of(value.find("exciter"))).to_equal(std::string{"bow"});
		expect(*deluge::serialization::text_of(value.find("resonator"))).to_equal(std::string{"bowed"});
		pool::ResonatorSound back;
		expect(RowCodec<ResonatorRow>::decode(value, back)).to_equal(true);
		expect(static_cast<int>(back.exciter)).to_equal(static_cast<int>(pool::ExciterKind::Bow));
		expect(static_cast<int>(back.resonator)).to_equal(static_cast<int>(pool::ResonatorKind::Bowed));
	});

	it("keeps a ringing String note through a switch to Bowed", _ {
		const auto played = [](bool edit) {
			ResRig rig{resonator_state()};
			Script s;
			s[0] = {note_on(1, 57)};
			if (edit) {
				s[3] = {setting(kResonatorResonator, 2.f)};
			}
			std::vector<float> out = run(rig, s, 4).left;
			rig.inst.on_main_thread();
			const std::vector<float> more = run(rig, {}, 8).left;
			out.insert(out.end(), more.begin(), more.end());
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

	it("keeps a ringing Bowed note through a switch to String", _ {
		const auto played = [](bool edit) {
			ResRig rig{resonator_state({.exciter = pool::ExciterKind::Bow, .resonator = pool::ResonatorKind::Bowed})};
			Script s;
			s[0] = {note_on(1, 57)};
			if (edit) {
				s[20] = {setting(kResonatorResonator, 0.f)};
			}
			std::vector<float> out = run(rig, s, 21).left;
			rig.inst.on_main_thread();
			const std::vector<float> more = run(rig, {}, 8).left;
			out.insert(out.end(), more.begin(), more.end());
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

	it("plays Bowed near String's level at the defaults", _ {
		const auto loudest = [](const pool::ResonatorSound& sound) {
			ResRig rig{resonator_state(sound)};
			Script s;
			s[0] = {note_on(1, 57)};
			const std::vector<float> y = run(rig, s, 700).left; // 1 s
			return peak(y, 0, y.size());
		};
		const float string = loudest({});
		const float bowed = loudest({.exciter = pool::ExciterKind::Bow, .resonator = pool::ResonatorKind::Bowed});
		to_be_at_most(expect(std::fabs(20.0 * std::log10(bowed / string))), 6.0);
	});

	it("plays the next note as Bowed after the setting, sustaining while held", _ {
		const pool::ResonatorSound bowed{.exciter = pool::ExciterKind::Bow, .resonator = pool::ResonatorKind::Bowed};
		ResRig edited{resonator_state({.exciter = pool::ExciterKind::Bow})};
		Script set;
		set[0] = {setting(kResonatorResonator, 2.f)};
		std::ignore = run(edited, set, 2);
		edited.inst.on_main_thread();
		ResRig fresh{resonator_state(bowed)};
		std::ignore = run(fresh, {}, 2);
		Script s;
		s[0] = {note_on(1, 57)};
		const std::vector<float> a = run(edited, s, 600).left;
		const std::vector<float> b = run(fresh, s, 600).left;
		std::size_t differ = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			differ += a[i] != b[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		const float early = peak(a, 300 * kBlock, 450 * kBlock); // 64-sample blocks: 0.44–0.65 s, then 0.65–0.87 s
		const float late = peak(a, 450 * kBlock, 600 * kBlock);
		expect(early).to_be_greater_than(0.001f);
		to_be_at_most(expect(std::fabs(20.0 * std::log10(late / early))), 1.0);
	});

	it("books the Bowed costs for a Bowed sound", _ {
		const pool::ResonatorSound bowed{.resonator = pool::ResonatorKind::Bowed};
		const pool::CostTable want = pool::kResonatorBowedCosts + pool::tone_costs(bowed.tone);
		expect(ResonatorRow::costs_for(bowed).mono).to_equal(want.mono);
		expect(ResonatorRow::costs_for(bowed).poly4).to_equal(want.poly4);
	});

	it("publishes Body as the resonator's fourth step", _ {
		const plugin::FloatParam& resonator = ResonatorRow::params()[kResonatorResonator];
		expect(resonator.max).to_equal(3.f);
		expect(std::string{resonator.choices[3]}).to_equal(std::string{"Body"});
	});

	it("saves Body as its word", _ {
		const auto value = RowCodec<ResonatorRow>::encode({.resonator = pool::ResonatorKind::Body});
		expect(*deluge::serialization::text_of(value.find("resonator"))).to_equal(std::string{"body"});
		pool::ResonatorSound back;
		expect(RowCodec<ResonatorRow>::decode(value, back)).to_equal(true);
		expect(static_cast<int>(back.resonator)).to_equal(static_cast<int>(pool::ResonatorKind::Body));
	});

	it("plays the next note as Body after the setting", _ {
		ResRig edited{resonator_state()};
		Script set;
		set[0] = {setting(kResonatorResonator, 3.f)};
		std::ignore = run(edited, set, 2);
		edited.inst.on_main_thread();
		ResRig fresh{resonator_state({.resonator = pool::ResonatorKind::Body})};
		std::ignore = run(fresh, {}, 2);
		Script s;
		s[0] = {note_on(1, 57)};
		const std::vector<float> a = run(edited, s, 8).left;
		const std::vector<float> b = run(fresh, s, 8).left;
		std::size_t differ = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			differ += a[i] != b[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		expect(peak(a, 0, a.size())).to_be_greater_than(0.001f);
	});

	it("fades a ringing String note when the resonator turns Body", _ {
		ResRig rig{resonator_state()};
		Script s;
		s[0] = {note_on(1, 57)};
		s[6] = {setting(kResonatorResonator, 3.f)};
		const std::vector<float> before = run(rig, s, 8).left;
		rig.inst.on_main_thread();
		const std::vector<float> after = run(rig, {}, 6).left;
		const float ringing = peak(before, 4 * kBlock, 8 * kBlock);
		expect(ringing).to_be_greater_than(0.001f);
		to_be_at_most(expect(peak(after, 0, after.size())), ringing * 1.122f);
		expect(peak(after, 2 * kBlock, after.size())).to_equal(0.f);
	});

	it("plays Body near String's level at the defaults", _ {
		const auto loudest = [](const pool::ResonatorSound& sound) {
			ResRig rig{resonator_state(sound)};
			Script s;
			s[0] = {note_on(1, 57)};
			const std::vector<float> y = run(rig, s, 700).left;
			return peak(y, 0, y.size());
		};
		const float string = loudest({});
		const float body = loudest({.resonator = pool::ResonatorKind::Body});
		to_be_at_most(expect(std::fabs(20.0 * std::log10(body / string))), 6.0);
	});

	it("plays Body near String's level with every line the period and unmixed", _ {
		const auto loudest = [](const pool::ResonatorSound& sound, bool corner) {
			ResRig rig{resonator_state(sound)};
			Script s;
			s[0] = {note_on(1, 57)};
			if (corner) {
				s[0].insert(s[0].begin(), {setting(kResonatorStructure, 0.f), setting(kResonatorCharacter, 0.f)});
			}
			const std::vector<float> y = run(rig, s, 700).left;
			return peak(y, 0, y.size());
		};
		const float string = loudest({}, false);
		const float body = loudest({.resonator = pool::ResonatorKind::Body}, true);
		to_be_at_most(expect(std::fabs(20.0 * std::log10(body / string))), 6.0);
	});

	it("books the Body costs for a Body sound", _ {
		const pool::ResonatorSound body{.resonator = pool::ResonatorKind::Body};
		const pool::CostTable want = pool::kResonatorBodyCosts + pool::tone_costs(body.tone);
		expect(ResonatorRow::costs_for(body).mono).to_equal(want.mono);
		expect(ResonatorRow::costs_for(body).poly4).to_equal(want.poly4);
	});

	it("keeps a ringing note as it was across an exciter edit", _ {
		const auto played = [&](bool edited) {
			ResRig rig{resonator_state()};
			Script s;
			s[0] = {note_on(1, 57)};
			std::vector<float> out;
			for (std::size_t b = 0; b < 12; ++b) {
				if (edited && b == 4) {
					expect(rig.inst.set_state(resonator_state({.exciter = pool::ExciterKind::Mallet}))).to_equal(true);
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

CPPSPEC_SPEC(resonator)
