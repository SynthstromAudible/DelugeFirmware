// The layer's note sources and its slot program: LastNote (the latest note a layer started, with its tuning) and
// LowestHeldNote (its held keys only, keeping the last value when every key lifts), in semitones / 127, so a depth-1
// cable onto a 0–127 param gives the note exactly; cables onto a layer's slot params compile into a program of their
// own, leaving the part program as it was.

#include "plugin/events.h"
#include "plugin/types/float_param.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"

#include "test_host.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include <cppspec.hpp>

import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.rows;

namespace {

using namespace spec_modern;

/// Starts @p key in layer 0 (and layer 1 when @p both) of @p notes.
Note& play(NoteMap& notes, int16_t key, plugin::NoteId id, bool both = false) {
	Note evicted;
	Note& n = notes.start(plugin::NoteOn{.note_id = id, .key = key}, evicted);
	static const int kPool = 0;
	n.voices[0] = {.pool = &kPool, .voice = static_cast<uint32_t>(id)};
	if (both) {
		n.voices[1] = {.pool = &kPool, .voice = static_cast<uint32_t>(id) + 100};
	}
	notes.started(n);
	return n;
}

/// A kind's params as a slot holds them: a pitch 0–127 first, its dry/wet.
constexpr std::array<plugin::FloatParam, 3> kPitchKind{
    plugin::FloatParam{.id = plugin::ParamId{0},
	                   .name = "pitch",
	                   .min = 0.f,
	                   .max = 127.f,
	                   .default_value = 57.f,
	                   .scope = plugin::ModScope::Layer},
    plugin::FloatParam{.id = plugin::ParamId{1},
	                   .name = "damping",
	                   .min = 0.f,
	                   .max = 1.f,
	                   .default_value = 0.5f,
	                   .scope = plugin::ModScope::Layer},
    plugin::FloatParam{.id = plugin::kDryWetParam,
	                   .name = "dry/wet",
	                   .min = 0.f,
	                   .max = 1.f,
	                   .default_value = 1.f,
	                   .scope = plugin::ModScope::Layer},
};

[[nodiscard]] bool same_pass(const matrix::Program::Pass& a, const matrix::Program::Pass& b) {
	return a.source == b.source && a.slot == b.slot && a.target == b.target && a.polarity == b.polarity
	       && a.invert == b.invert && a.bipolar == b.bipolar && a.exponent == b.exponent && a.num_depth == b.num_depth
	       && a.num_param == b.num_param && a.cabled == b.cabled && a.num_cabled == b.num_cabled;
}
[[nodiscard]] bool same_program(const matrix::Program& a, const matrix::Program& b) {
	bool dests = a.num_dests == b.num_dests;
	for (std::size_t d = 0; dests && d < a.num_dests; ++d) {
		dests = a.dests[d].id == b.dests[d].id && a.dests[d].scope == b.dests[d].scope;
	}
	return dests && same_pass(a.pass[0], b.pass[0]) && same_pass(a.pass[1], b.pass[1]) && a.cabled == b.cabled
	       && a.span == b.span && a.sources_read == b.sources_read && a.pooled == b.pooled;
}

} // namespace

// clang-format off
describe notes("a layer's note sources and slot program", ${
	it("names the note sources and reads them as unipolar layer sources", _ {
		expect(std::string{matrix::kSourceNames[std::to_underlying(matrix::Source::LastNote)]}).to_equal(std::string{"lastNote"});
		expect(std::string{matrix::kSourceNames[std::to_underlying(matrix::Source::LowestHeldNote)]}).to_equal(std::string{"lowestNote"});
		expect(matrix::native_bipolar(matrix::Source::LastNote)).to_be_false();
		expect(matrix::part_source(matrix::Source::LowestHeldNote)).to_be_false();
	});

	it("takes LAST_NOTE from the latest note a layer started, with its tuning, and keeps it when the note ends", _ {
		NoteMap notes;
		Note& a = play(notes, 60, 1, true);
		a.tuning = 0.5f;
		expect(notes.last_note(0)).to_equal(60.5f);
		play(notes, 64, 2);
		expect(notes.last_note(0)).to_equal(64.f);
		expect(notes.last_note(1)).to_equal(60.5f); // layer 1 played only the first
		notes.retire(a.voices[0].pool, 2, [](const Note&) {});
		expect(notes.last_note(0)).to_equal(64.f);
	});

	it("takes LOWEST_HELD_NOTE from held keys only and holds its value when every key lifts", _ {
		NoteMap notes;
		play(notes, 60, 1);
		play(notes, 55, 2);
		expect(notes.lowest_held(0)).to_equal(55.f);
		notes.for_each_match(2, plugin::kAnyKey, plugin::kAnyKey, plugin::kAnyKey, [&](Note& n) { notes.release(n); });
		expect(notes.lowest_held(0)).to_equal(60.f);
		notes.for_each_match(1, plugin::kAnyKey, plugin::kAnyKey, plugin::kAnyKey, [&](Note& n) { notes.release(n); });
		expect(notes.lowest_held(0)).to_equal(60.f);
		play(notes, 48, 3);
		expect(notes.lowest_held(0)).to_equal(48.f);
	});

	it("gives the note exactly through a depth-1 cable from LAST_NOTE onto a 0–127 param", _ {
		Direct::State::Layer layer;
		layer.cables[layer.cable_count++] = {.source = matrix::Source::LastNote, .target = static_cast<uint16_t>(deluge::instruments::modern::audio::layers::slot_param_id(3, 0)), .slot = 1};
		const std::array<deluge::instruments::modern::audio::layers::SlotParams, 1> chain{deluge::instruments::modern::audio::layers::SlotParams{.slot = 3, .params = kPitchKind}};
		matrix::Program program;
		expect(deluge::instruments::modern::audio::layers::compile_slots(layer, chain, program)).to_equal(matrix::CompileError::None);
		expect(program.pass[std::to_underlying(matrix::ModScope::Layer)].num_param).to_equal(uint8_t{1});
		std::array<float, matrix::kDepthSlots> depths{};
		depths[1] = 1.f;
		std::array<float, matrix::kMaxDestinations> bases{};
		for (int note = 0; note < 128; ++note) {
			matrix::Sources sources{};
			sources[std::to_underlying(matrix::Source::LastNote)] = static_cast<float>(note) / 127.f;
			std::array<float, matrix::kMaxDestinations> values{};
			matrix::evaluate(program, matrix::ModScope::Layer, sources, depths, bases, values);
			expect(values[0]).to_equal(static_cast<float>(note));
		}
	});

	it("compiles a cable to a slot param into the slot program, the part program unchanged", _ {
		Direct::State::Layer plain;
		Direct::State::Layer cabled = plain;
		cabled.cables[cabled.cable_count++] = {.source = matrix::Source::Macro1, .target = static_cast<uint16_t>(deluge::instruments::modern::audio::layers::slot_param_id(3, 31)), .slot = 2};
		cabled.cables[cabled.cable_count++] = {.source = matrix::Source::Lfo1, .to_depth = true, .target = 2, .slot = 3};
		matrix::Program a;
		matrix::Program b;
		expect(deluge::instruments::modern::audio::layers::compile_layer<WarpRow>(plain, a)).to_equal(matrix::CompileError::None);
		expect(deluge::instruments::modern::audio::layers::compile_layer<WarpRow>(cabled, b)).to_equal(matrix::CompileError::None);
		expect(same_program(a, b)).to_be_true();
		const std::array<deluge::instruments::modern::audio::layers::SlotParams, 1> chain{deluge::instruments::modern::audio::layers::SlotParams{.slot = 3, .params = kPitchKind}};
		matrix::Program slots;
		expect(deluge::instruments::modern::audio::layers::compile_slots(cabled, chain, slots)).to_equal(matrix::CompileError::None);
		const auto& pass = slots.pass[std::to_underlying(matrix::ModScope::Layer)];
		expect(pass.num_param).to_equal(uint8_t{1});
		expect(pass.num_depth).to_equal(uint8_t{1});
		expect(slots.dests[pass.cabled[0]].id).to_equal(static_cast<uint16_t>(deluge::instruments::modern::audio::layers::slot_param_id(3, 31)));
		Direct::State::Layer per_note = plain;
		per_note.cables[per_note.cable_count++] = {.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(deluge::instruments::modern::audio::layers::slot_param_id(3, 0)), .slot = 2};
		expect(deluge::instruments::modern::audio::layers::compile_slots(per_note, chain, slots)).to_equal(matrix::CompileError::PartSourceOnLayer);
	});
});
// clang-format on

CPPSPEC_SPEC(notes)
