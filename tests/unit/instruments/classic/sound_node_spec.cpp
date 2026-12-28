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

#include "instruments/classic/schema/sound.h"

#include "instruments/classic/composed_state.h"
#include "instruments/classic/sound_state.h"
#include "plugin/plugin.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/sync.h"
#include "plugin/types/voice_priority.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
import deluge.serialization.value;
#include "support/printers/schema_report_printer.h"
#include "support/printers/sound_record_printer.h"
#include "support/printers/value_printer.h"
#include "synth/engines/engine_state.h"
#include "synth/modulation/envelope_state.h"
#include "synth/sources/source_state.h"
#include "synth/types/lfo_type.h"
#include "synth/types/polyphony_mode.h"
#include "synth/types/sample_repeat_mode.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;

namespace {

namespace sch = deluge::serialization::schema;
using namespace deluge::synth;
using namespace deluge::dsp::fixed::pitch_shift;
using deluge::instruments::classic::SlotMemory;
using deluge::instruments::classic::SoundState;
using deluge::plugin::CodecContext;
using deluge::plugin::InterpolationMode;
using deluge::plugin::SyncLevel;
using deluge::plugin::SyncType;
using deluge::plugin::VoicePriority;
using deluge::serialization::Value;
using Phase = deluge::dsp::UQ<32>;

Value written(const SoundState& sound, int32_t tick_magnitude) {
	sch::ValueWriter out;
	deluge::instruments::classic::schema::write_sound_node(sound, out,
	                                                       CodecContext{.input_tick_magnitude = tick_magnitude});
	return std::move(out).take();
}

std::expected<SoundState, sch::LoadError> read_back(const Value& entries, SoundState onto, int32_t tick_magnitude) {
	sch::WalkContext walk;
	sch::ValueReader in{entries};
	return deluge::instruments::classic::schema::read_sound_node(
	    in, std::move(onto), CodecContext{.input_tick_magnitude = tick_magnitude}, walk);
}

/// The value at @p path (keys and list indices joined by `/`) in @p root.
Value at(const Value& root, std::string_view path) {
	const Value* value = &root;
	while (!path.empty() && value != nullptr) {
		const std::size_t slash = path.find('/');
		const std::string_view step = path.substr(0, slash);
		std::size_t index = 0;
		if (std::from_chars(step.data(), step.data() + step.size(), index).ec == std::errc{} && value->is_array()) {
			value = index < value->items().size() ? &value->items()[index] : nullptr;
		}
		else {
			value = value->find(step);
		}
		path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
	}
	return value != nullptr ? *value : Value::make_null();
}

std::vector<std::string> keys(const Value& map) {
	std::vector<std::string> found;
	for (const auto& [key, value] : map.entries()) {
		found.push_back(key);
	}
	return found;
}

SourceRange range(int16_t top_note, std::string file) {
	return {.top_note = top_note,
	        .file_path = std::move(file),
	        .zone = {.start = 10, .end = 5'000'000'000, .loop_start = 20, .loop_end = 1500},
	        .tuning = {.transpose = -3, .cents = 7}};
}

SampleState sample() {
	return {.playback = {.repeat_mode = SampleRepeatMode::Loop,
	                     .time_stretch_amount = -5,
	                     .interpolation = InterpolationMode::Linear,
	                     .pitch_and_speed_independent = true,
	                     .reversed = true},
	        .ranges = {range(60, "SAMPLES/a.wav"), range(127, "SAMPLES/b.wav")}};
}

/// A subtractive sound with a sample slot of two ranges and a wavetable slot, every part away from its default.
SoundState subtractive() {
	SoundState sound;
	const WavetableState wavetable{
	    .pitch = {.tuning = {.transpose = 12, .cents = -20}, .retrigger = Phase::from_raw(0x40000000)},
	    .ranges = {range(127, "SAMPLES/WAVETABLE/w.wav")}};
	sound.plays.engine = SubtractiveState{.oscillators = {.slots = {sample(), wavetable}, .sync = true}};
	sound.plays.voicing = {.polyphony = PolyphonyMode::Legato,
	                       .max_voices = 5,
	                       .priority = VoicePriority::High,
	                       .master = {.transpose = 2, .cents = -4},
	                       .unison = {.count = 3, .detune = 12, .spread = 40}};
	sound.plays.instrument_lfos[0] = {
	    .shape = LFOType::Saw, .sync_type = SyncType::Triplet, .sync_level = SyncLevel::Eighth};
	sound.plays.voice_lfos[1] = {
	    .shape = LFOType::Warbler, .sync_type = SyncType::Dotted, .sync_level = SyncLevel::None};
	sound.plays.envelopes[1] = {.mode = EnvelopeMode::Ahd, .follow = EnvelopeFollow::Y, .curve = -10};
	sound.plays.fx.delay.ping_pong = false;
	sound.plays.fx.compressor.attack = deluge::dsp::Q<31>::from_raw(1 << 24);
	return sound;
}

SoundState ring_mod() {
	SoundState sound;
	sound.plays.engine = RingModState{
	    .oscillators = {.slots = {VaState{.pitch = {.tuning = {.transpose = 7}}, .shape = VaShape::Supersaw},
		                          InputState{.pitch = {}, .channel = InputChannel::Stereo}}}};
	return sound;
}

SoundState fm() {
	SoundState sound;
	FmState state;
	state.carriers[1].tuning.cents = 30;
	state.modulators[0].retrigger = Phase::from_raw(123);
	state.modulators[1].retrigger = std::nullopt;
	state.sync = true;
	state.modulator1_to_modulator0 = true;
	sound.plays.engine = state;
	return sound;
}

DxPatch patch() {
	DxPatch patch{.engine_mode = 2, .random_detune = -9};
	for (std::size_t i = 0; i < patch.params.size(); ++i) {
		patch.params[i] = static_cast<uint8_t>(i * 7);
	}
	return patch;
}

SoundState dx7() {
	SoundState sound;
	sound.plays.engine = Dx7State{.pitch = {.tuning = {.transpose = -24}}, .patch = patch()};
	return sound;
}

/// A sound whose recall holds a parked sample slot, and the FM and DX7 states another engine left.
SoundState recalling() {
	SoundState sound;
	sound.recall.slots[0] = SlotMemory{.parked = sample(),
	                                   .playback = {.repeat_mode = SampleRepeatMode::Once},
	                                   .ranges = {range(80, "SAMPLES/c.wav")},
	                                   .sample_pitch = {.tuning = {.cents = 5}}};
	sound.recall.modulators[1].tuning.transpose = 5;
	sound.recall.modulator1_to_modulator0 = true;
	sound.recall.sync = true;
	sound.recall.dx7 = Dx7State{.pitch = {}, .patch = patch()};
	return sound;
}

} // namespace

// clang-format off
describe sound_node("a classic sound's node, by schema", ${
	it("reads back each engine's sound at tick magnitudes 1 and 3", _ {
		for (const SoundState& sound : {subtractive(), ring_mod(), fm(), dx7(), recalling()}) {
			for (const int32_t tick : {1, 3}) {
				const auto read = read_back(written(sound, tick), SoundState{}, tick);
				expect(read).to_have_value();
				expect(*read).to_equal(sound);
			}
		}
	});

	it("writes a sample zone's end of -1 as the file did, and reads it back", _ {
		SoundState sound = subtractive();
		SampleState unset = sample();
		unset.ranges[0].zone.end = std::numeric_limits<uint64_t>::max(); // the file's -1, read sign-extended
		std::get<SubtractiveState>(sound.plays.engine).oscillators.slots[0] = unset;
		const Value entries = written(sound, 1);
		expect(at(entries, "plays/engine/oscillators/slots/0/ranges/0/zone/end")).to_equal(Value::make_integer(-1));
		const auto read = read_back(entries, SoundState{}, 1);
		expect(read).to_have_value();
		expect(*read).to_equal(sound);
	});

	it("writes a DX7 patch's 156 bytes as hex", _ {
		const Value params = at(written(dx7(), 1), "plays/engine/patch/params");
		expect(params.is_text() ? params.str().size() : std::size_t{0}).to_equal(std::size_t{312});
	});

	it("writes an LFO's sync level relative to the song's tick magnitude", _ {
		expect(at(written(subtractive(), 1), "plays/instrumentLfos/0/syncLevel")).to_equal(Value::make_integer(4));
	});

	it("writes a default sound's plays and recall", _ {
		expect(keys(written(SoundState{}, 1))).to_equal(std::vector<std::string>{"plays", "recall"});
	});

	it("keeps what it reads onto where the node is silent", _ {
		const auto read = read_back(Value::make_map(), fm(), 1);
		expect(read).to_have_value();
		expect(*read).to_equal(fm());
	});
});
// clang-format on

CPPSPEC_SPEC(sound_node);
