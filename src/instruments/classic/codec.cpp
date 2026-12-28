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

#include "instruments/classic/codec.h"
#include "effects/state.h"
#include "effects/words.h"
#include "instruments/classic/composed_state.h"
#include "instruments/classic/flat_layout.h"
#include "instruments/classic/flat_sound_state.h"
#include "instruments/classic/setting_rows.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/source_constants.h"
#include "instruments/classic/state_access.h"

#include "effects/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/dx7_init_voice.h"
#include "instruments/classic/engine_params.h"
#include "instruments/classic/words.h"
#include "plugin/plugin.h"
#include "plugin/state_handle.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/param.h"
#include "plugin/types/sync.h"
#include "plugin/types/voice_priority.h"
#include "serialization/firmware_version.h"
#include "serialization/tree.h"
import deluge.serialization.value;
#include "synth/engines/engine_state.h"
#include "synth/modulation/envelope_state.h"
#include "synth/modulation/lfo_state.h"
#include "synth/sources/source_state.h"
#include "synth/voice/voicing_state.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::instruments::classic {

using serialization::Value;

namespace {

/// The top-level keys encode writes, in file order: the sound's own, and its effects'.
constexpr std::array<std::string_view, 31> kStateKeys{"polyphonic",
                                                      "voicePriority",
                                                      "sideChainSend",
                                                      "mode",
                                                      "transpose",
                                                      "cents",
                                                      "modFXType",
                                                      "lpfMode",
                                                      "hpfMode",
                                                      "filterRoute",
                                                      "clippingAmount",
                                                      "maxVoices",
                                                      "osc1",
                                                      "osc2",
                                                      "dx7",
                                                      "lfo1",
                                                      "lfo2",
                                                      "lfo3",
                                                      "lfo4",
                                                      "envelope1Settings",
                                                      "envelope2Settings",
                                                      "envelope3Settings",
                                                      "envelope4Settings",
                                                      "modulator1",
                                                      "modulator2",
                                                      "unison",
                                                      "midiOutput",
                                                      "delay",
                                                      "sidechain",
                                                      "audioCompressor",
                                                      "stutter"};

/// A run of kStateKeys: where it starts and how many keys it holds.
struct KeyRun {
	size_t first;
	size_t count;
};
constexpr KeyRun kHeadKeys{.first = 0, .count = 6};            ///< polyphonic … cents
constexpr KeyRun kEffectAttributeKeys{.first = 6, .count = 5}; ///< modFXType … clippingAmount
constexpr KeyRun kMaxVoicesKeys{.first = 11, .count = 1};      ///< maxVoices
constexpr KeyRun kBodyKeys{.first = 12, .count = 14};          ///< osc1 … unison
constexpr KeyRun kMidiOutputKeys{.first = 26, .count = 1};     ///< midiOutput
constexpr KeyRun kDelayKeys{.first = 27, .count = 1};          ///< delay
constexpr KeyRun kEffectTagKeys{.first = 28, .count = 3};      ///< sidechain, audioCompressor, stutter
static_assert(kEffectTagKeys.first + kEffectTagKeys.count == kStateKeys.size());

/// The keys of kStateKeys whose entries are the host's, the sound's routing (`project::encode_routing` writes them; the
/// instrument library does not depend on the model's): the instrument holds none of them, only their place in the file.
constexpr std::array<std::string_view, 2> kHostKeys{"sideChainSend", "midiOutput"};

/// Whether @p key is one of the host's (kHostKeys).
constexpr bool is_host_key(std::string_view key) {
	return std::ranges::contains(kHostKeys, key);
}
static_assert(std::ranges::count_if(kStateKeys, is_host_key) == std::ssize(kHostKeys), "every host key is a state key");

/// The keys of kStateKeys the instrument writes, in file order: all but the host's.
constexpr auto kInstrumentKeys = [] {
	std::array<std::string_view, kStateKeys.size() - kHostKeys.size()> keys{};
	std::ranges::copy_if(kStateKeys, keys.begin(), std::not_fn(is_host_key));
	return keys;
}();

/// The top-level key of older files decode still reads and encode never writes: the sidechain by its old name, as the
/// factory presets and official firmware write it.
constexpr std::array<std::string_view, 1> kOldStateKeys{"compressor"};

/// A number as a file holds it: a 32-bit signed integer, whatever the field's own type.
Value number(int64_t value) {
	return Value::make_integer(static_cast<int32_t>(value));
}

Value text(std::string_view value) {
	return Value::make_text(std::string(value));
}

/// @p bytes as upper-case hex, two digits a byte.
std::string hex(std::span<const uint8_t> bytes) {
	constexpr std::string_view kDigits = "0123456789ABCDEF";
	std::string out;
	out.reserve(bytes.size() * 2);
	for (uint8_t b : bytes) {
		out.push_back(kDigits[b >> 4]);
		out.push_back(kDigits[b & 15]);
	}
	return out;
}

Value boxed(std::string_view name, Value value) {
	auto box = Value::make_map();
	box.set(std::string(name), std::move(value));
	return box;
}

void append(Value& to, const Value& from) {
	for (const auto& [key, value] : from.entries()) {
		to.set(key, value);
	}
}

// The components' entries: each writes its own keys.

/// A sample range's file, tuning and zone, into @p map.
void sample_range_entry(Value& map, const synth::SourceRange& range) {
	map.set("fileName", text(range.file_path));
	if (range.tuning.transpose != 0) {
		map.set("transpose", number(range.tuning.transpose));
	}
	if (range.tuning.cents != 0) {
		map.set("cents", number(range.tuning.cents));
	}
	auto zone_map = Value::make_map();
	zone_map.set("startSamplePos", number(static_cast<int64_t>(range.zone.start)));
	zone_map.set("endSamplePos", number(static_cast<int64_t>(range.zone.end)));
	if (range.zone.loop_start != 0) {
		zone_map.set("startLoopPos", number(range.zone.loop_start));
	}
	if (range.zone.loop_end != 0) {
		zone_map.set("endLoopPos", number(range.zone.loop_end));
	}
	map.set("zone", std::move(zone_map));
}

/// A sample oscillator's entries after its type: how it plays and its ranges.
void sample_entries(Value& map, const synth::SampleState& sample) {
	const synth::SamplePlayback& p = sample.playback;
	map.set("loopMode", number(std::to_underlying(p.repeat_mode)));
	map.set("reversed", number(p.reversed ? 1 : 0));
	map.set("timeStretchEnable", number(p.pitch_and_speed_independent ? 1 : 0));
	map.set("timeStretchAmount", number(p.time_stretch_amount));
	if (p.interpolation == plugin::InterpolationMode::Linear) {
		map.set("linearInterpolation", number(1));
	}
	if (sample.ranges.size() == 1) {
		sample_range_entry(map, sample.ranges.front());
	}
	else if (sample.ranges.size() > 1) {
		auto list = Value::make_array();
		for (size_t e = 0; e < sample.ranges.size(); e++) {
			auto range = Value::make_map();
			if (e != sample.ranges.size() - 1) {
				range.set("rangeTopNote", number(sample.ranges[e].top_note));
			}
			sample_range_entry(range, sample.ranges[e]);
			list.append(boxed("sampleRange", std::move(range)));
		}
		map.set("sampleRanges", std::move(list));
	}
}

/// An oscillator's pitch entries: its tuning, the sync when it is the second and syncs, its retrigger phase.
void pitch_entries(Value& map, const synth::Pitch& pitch, size_t s, bool sync) {
	map.set("transpose", number(pitch.tuning.transpose));
	map.set("cents", number(pitch.tuning.cents));
	if (s == 1 && sync) {
		map.set("oscillatorSync", number(1));
	}
	map.set("retrigPhase", number(phase_word(pitch.retrigger)));
}

/// A wavetable oscillator's ranges: one file, or each range's top note (but the last's) and file.
void wavetable_entries(Value& map, const synth::WavetableState& wavetable) {
	if (wavetable.ranges.size() == 1) {
		map.set("fileName", text(wavetable.ranges.front().file_path));
	}
	else if (wavetable.ranges.size() > 1) {
		auto list = Value::make_array();
		for (size_t e = 0; e < wavetable.ranges.size(); e++) {
			auto range = Value::make_map();
			if (e != wavetable.ranges.size() - 1) {
				range.set("rangeTopNote", number(wavetable.ranges[e].top_note));
			}
			range.set("fileName", text(wavetable.ranges[e].file_path));
			list.append(boxed("wavetableRange", std::move(range)));
		}
		map.set("wavetableRanges", std::move(list));
	}
}

/// The DX7 engine's entry: its pitch, its patch's bytes, and its engine mode and random detune where they are set.
Value dx7_entry(const synth::Dx7State& dx7) {
	auto map = Value::make_map();
	map.set("transpose", number(dx7.pitch.tuning.transpose));
	map.set("cents", number(dx7.pitch.tuning.cents));
	map.set("retrigPhase", number(phase_word(dx7.pitch.retrigger)));
	if (dx7.patch) {
		map.set("patch", text(hex(dx7.patch->params)));
		if (dx7.patch->engine_mode != 0) {
			map.set("engineMode", number(dx7.patch->engine_mode));
		}
		if (dx7.patch->random_detune != 0) {
			map.set("randomDetune", number(dx7.patch->random_detune));
		}
	}
	return map;
}

/// Oscillator @p s of a subtractive or ring-mod sound, by its kind.
Value slot_entry(const synth::SlotState& slot, OscType type, size_t s, bool sync) {
	auto map = Value::make_map();
	map.set("type", text(to_string(type)));
	if (const auto* sample = std::get_if<synth::SampleState>(&slot)) {
		sample_entries(map, *sample);
		return map;
	}
	if (const auto* va = std::get_if<synth::VaState>(&slot)) {
		pitch_entries(map, va->pitch, s, sync);
	}
	else if (const auto* wavetable = std::get_if<synth::WavetableState>(&slot)) {
		pitch_entries(map, wavetable->pitch, s, sync);
		wavetable_entries(map, *wavetable);
	}
	else if (const auto* input = std::get_if<synth::InputState>(&slot)) {
		pitch_entries(map, input->pitch, s, sync);
	}
	return map;
}

/// Oscillator @p s's entry in @p state: an FM carrier's pitch, or the slot's kind.
Value oscillator_entry(const SoundState& state, size_t s) {
	if (const auto* fm = std::get_if<synth::FmState>(&state.plays.engine)) {
		auto map = Value::make_map();
		pitch_entries(map, fm->carriers[s], s, fm->sync);
		return map;
	}
	const synth::DualSourceState& dual = *dual_of(state.plays);
	return slot_entry(dual.slots[s], source_type(state, static_cast<SourceId>(s)), s, oscillator_sync(state));
}

/// The envelope an `envelope<n>Settings` key names.
std::optional<size_t> envelope_index(std::string_view key) {
	if (key.size() != 17 || !key.starts_with("envelope") || !key.ends_with("Settings") || key[8] < '1'
	    || key[8] > '4') {
		return std::nullopt;
	}
	return static_cast<size_t>(key[8] - '1');
}

/// An envelope's entry as main writes it: nothing for the classic ADSR; otherwise its mode and curve, and its follow
/// input when that is not Z.
std::optional<Value> envelope_entry(const synth::EnvelopeState& e) {
	if (e.is_default()) {
		return std::nullopt;
	}
	auto map = Value::make_map();
	map.set("mode", text(synth::to_string(e.mode)));
	map.set("curve", number(e.curve));
	if (e.follow != synth::EnvelopeFollow::Z) {
		map.set("follow", text(synth::to_string(e.follow)));
	}
	return map;
}

Value lfo_entry(const synth::LfoState& lfo_state, const plugin::CodecContext& context) {
	auto map = Value::make_map();
	map.set("type", text(to_string(lfo_state.shape)));
	map.set("syncLevel",
	        number(plugin::sync_level_to_file(plugin::index_of(lfo_state.sync_level), context.input_tick_magnitude)));
	map.set("syncType", number(std::to_underlying(lfo_state.sync_type)));
	return map;
}

Value modulator_entry(const synth::Pitch& pitch, size_t m, bool routing) {
	auto map = Value::make_map();
	map.set("transpose", number(pitch.tuning.transpose));
	map.set("cents", number(pitch.tuning.cents));
	map.set("retrigPhase", number(phase_word(pitch.retrigger)));
	if (m == 1) {
		map.set("toModulator1", number(routing ? 1 : 0));
	}
	return map;
}

std::optional<Value> scalar_entry(const SoundState& state, std::string_view key) {
	const synth::VoicingState& v = state.plays.voicing;
	if (key == "polyphonic") {
		return text(to_string(v.polyphony));
	}
	if (key == "voicePriority") {
		return number(std::to_underlying(v.priority));
	}
	if (key == "mode") {
		return text(to_string(synth_mode(state)));
	}
	if (key == "transpose") {
		return v.master.transpose != 0 ? std::optional{number(v.master.transpose)} : std::nullopt;
	}
	if (key == "cents") {
		return v.master.cents != 0 ? std::optional{number(v.master.cents)} : std::nullopt;
	}
	if (key == "maxVoices") {
		return number(v.max_voices);
	}
	return std::nullopt;
}

/// Whether slot @p s differs between @p a and @p b in anything its entry writes or keeps.
bool slot_differs(const SoundState& a, const SoundState& b, size_t s) {
	const auto id = static_cast<SourceId>(s);
	return source_type(a, id) != source_type(b, id) || source_tuning(a, id) != source_tuning(b, id)
	       || sample_playback(a, id) != sample_playback(b, id) || !same_ranges(a, b, id)
	       || source_retrigger(a, id) != source_retrigger(b, id)
	       || (s == 1 && oscillator_sync(a) != oscillator_sync(b));
}

} // namespace

std::vector<std::string_view> changed_entries(const SoundState& a, const SoundState& b) {
	const synth::VoicingState va = voicing(a);
	const synth::VoicingState vb = voicing(b);
	const effects::EffectStates& fa = sound_effects(a);
	const effects::EffectStates& fb = sound_effects(b);
	const std::array<synth::Pitch, 2> ma = modulators(a);
	const std::array<synth::Pitch, 2> mb = modulators(b);
	const std::array<bool, kStateKeys.size()> differ{
	    va.polyphony != vb.polyphony,
	    va.priority != vb.priority,
	    false, // sideChainSend: the host's
	    synth_mode(a) != synth_mode(b),
	    va.master.transpose != vb.master.transpose,
	    va.master.cents != vb.master.cents,
	    fa.mod_fx != fb.mod_fx,
	    fa.filter.lpf_mode != fb.filter.lpf_mode,
	    fa.filter.hpf_mode != fb.filter.hpf_mode,
	    fa.filter.route != fb.filter.route,
	    fa.saturation != fb.saturation,
	    va.max_voices != vb.max_voices,
	    slot_differs(a, b, 0),
	    slot_differs(a, b, 1),
	    dx7_state(a) != dx7_state(b),
	    lfo(a, 0) != lfo(b, 0),
	    lfo(a, 1) != lfo(b, 1),
	    lfo(a, 2) != lfo(b, 2),
	    lfo(a, 3) != lfo(b, 3),
	    envelope(a, 0) != envelope(b, 0),
	    envelope(a, 1) != envelope(b, 1),
	    envelope(a, 2) != envelope(b, 2),
	    envelope(a, 3) != envelope(b, 3),
	    ma[0] != mb[0],
	    ma[1] != mb[1] || modulator1_to_modulator0(a) != modulator1_to_modulator0(b),
	    va.unison != vb.unison,
	    false, // midiOutput: the host's
	    fa.delay != fb.delay,
	    fa.sidechain != fb.sidechain,
	    fa.compressor != fb.compressor,
	    fa.stutter != fb.stutter,
	};
	std::vector<std::string_view> changed;
	for (size_t k = 0; k < kStateKeys.size(); k++) {
		if (differ[k]) {
			changed.push_back(kStateKeys[k]);
		}
	}
	return changed;
}

std::optional<Value> encode_entry(const SoundState& state, std::string_view key, const plugin::CodecContext& context,
                                  std::optional<int32_t> compressor_threshold) {
	if (deluge::effects::is_effect_key(key)) {
		return deluge::effects::encode_entry(state.plays.fx, key, context, compressor_threshold);
	}
	if (std::optional<Value> scalar = scalar_entry(state, key)) {
		return scalar;
	}
	const bool dx7 = synth_mode(state) == SynthMode::Dx7;
	if (key == "osc1" || key == "osc2") {
		if (dx7) {
			return std::nullopt; // the DX7 plays no oscillator
		}
		return oscillator_entry(state, key == "osc1" ? 0 : 1);
	}
	if (key == "dx7") {
		return dx7 ? std::optional{dx7_entry(dx7_state(state))} : std::nullopt;
	}
	if (key.size() == 4 && key.starts_with("lfo") && key[3] >= '1' && key[3] <= '4') {
		return lfo_entry(lfo(state, static_cast<size_t>(key[3] - '1')), context);
	}
	if (const std::optional<size_t> e = envelope_index(key)) {
		return envelope_entry(envelope(state, *e));
	}
	if (key == "modulator1" || key == "modulator2") {
		const auto* fm = std::get_if<synth::FmState>(&state.plays.engine);
		if (fm == nullptr) {
			return std::nullopt; // only FM writes its modulators
		}
		const size_t m = key == "modulator1" ? 0 : 1;
		return modulator_entry(fm->modulators[m], m, fm->modulator1_to_modulator0);
	}
	if (key == "unison") {
		const synth::UnisonState& u = state.plays.voicing.unison;
		auto map = Value::make_map();
		map.set("num", number(u.count));
		map.set("detune", number(u.detune));
		map.set("spread", number(u.spread));
		return map;
	}
	return std::nullopt;
}

SoundPieces encode_pieces(const SoundState& state, const plugin::CodecContext& context,
                          std::optional<int32_t> compressor_threshold, const serialization::Value* host) {
	SoundPieces pieces{.head = Value::make_map(),
	                   .effect_attributes = Value::make_map(),
	                   .max_voices = Value::make_map(),
	                   .body = Value::make_map(),
	                   .midi_output = Value::make_map(),
	                   .delay = Value::make_map(),
	                   .effect_tags = Value::make_map()};
	const auto put = [&](Value& piece, std::span<const std::string_view> keys) {
		for (const std::string_view key : keys) {
			if (host != nullptr && std::ranges::find(kHostKeys, key) != kHostKeys.end()) {
				if (const Value* entry = host->find(key)) {
					piece.set(std::string(key), *entry);
				}
			}
			else if (std::optional<Value> entry = encode_entry(state, key, context, compressor_threshold)) {
				piece.set(std::string(key), std::move(*entry));
			}
		}
	};
	// kStateKeys is file order; each piece is a run of it
	const std::span<const std::string_view> keys{kStateKeys};
	put(pieces.head, keys.subspan(kHeadKeys.first, kHeadKeys.count));
	put(pieces.effect_attributes, keys.subspan(kEffectAttributeKeys.first, kEffectAttributeKeys.count));
	put(pieces.max_voices, keys.subspan(kMaxVoicesKeys.first, kMaxVoicesKeys.count));
	put(pieces.body, keys.subspan(kBodyKeys.first, kBodyKeys.count));
	put(pieces.midi_output, keys.subspan(kMidiOutputKeys.first, kMidiOutputKeys.count));
	put(pieces.delay, keys.subspan(kDelayKeys.first, kDelayKeys.count));
	put(pieces.effect_tags, keys.subspan(kEffectTagKeys.first, kEffectTagKeys.count));
	return pieces;
}

Value encode(const SoundState& state, const plugin::CodecContext& context) {
	SoundPieces pieces = encode_pieces(state, context, std::nullopt);
	auto map = Value::make_map();
	append(map, pieces.head);
	append(map, pieces.effect_attributes);
	append(map, pieces.max_voices);
	append(map, pieces.body);
	append(map, pieces.midi_output);
	append(map, pieces.delay);
	append(map, pieces.effect_tags);
	return map;
}

std::span<const std::string_view> state_keys() {
	return kInstrumentKeys;
}

bool is_state_key(std::string_view key) {
	return std::ranges::contains(kInstrumentKeys, key);
}

serialization::Value with_state(const serialization::Value& element, const SoundState& state,
                                const plugin::CodecContext& context) {
	const serialization::Value encoded = encode(state, context);
	serialization::Value out = serialization::Value::make_map();
	std::vector<std::string_view> placed;
	if (element.is_map()) {
		for (const auto& [key, value] : element.entries()) {
			if (std::ranges::find(kOldStateKeys, key) != kOldStateKeys.end()) {
				continue; // the encoding writes it in its own form, and the old form read after it would undo it
			}
			if (!is_state_key(key)) {
				out.set(key, value);
				continue;
			}
			if (const serialization::Value* now = encoded.find(key)) {
				out.set(key, *now);
				placed.push_back(key);
			}
		}
	}
	for (const auto& [key, value] : encoded.entries()) {
		if (std::ranges::find(placed, std::string_view(key)) == placed.end()) {
			out.set(key, value);
		}
	}
	return out;
}

namespace {

int32_t int_or_zero(const Value& value) {
	return serialization::int_of(&value).value_or(0);
}

/// The most cents a tune can be: ±50, a quarter tone; cents × 42949672 (a cent's phase-increment step) overflows past
/// it.
constexpr int32_t kMaxCents = 50;

/// A cents attribute, held to ±kMaxCents: a file may hold any number.
int8_t cents_of(const Value& value) {
	return static_cast<int8_t>(std::clamp(int_or_zero(value), -kMaxCents, kMaxCents));
}

std::string_view text_of(const Value& value) {
	return value.is_scalar() ? std::string_view(value.str()) : std::string_view{};
}

/// What the reader knows of a source beyond its state: whether its ranges are wavetable ranges, and whether two of them
/// on one top note are refused (a file's) or kept in order (a slot's, whose runtime holds them).
struct SourceReading {
	bool wavetable_ranges{false};
	bool refuse_duplicates{true};
};

/// A source's ranges become @p wavetable ranges, keeping only their top notes, and there is at least one, as switching
/// a source to a sample or wavetable oscillator does when its ranges were the other kind.
void change_range_kind(SourceState& src, SourceReading& reading, bool wavetable) {
	if (reading.wavetable_ranges == wavetable) {
		return;
	}
	reading.wavetable_ranges = wavetable;
	for (RangeState& range : src.ranges) {
		range = RangeState{.top_note = range.top_note};
	}
	if (src.ranges.empty()) {
		src.ranges.push_back(RangeState{.top_note = kOpenTopNote});
	}
}

RangeState& first_range(SourceState& src) {
	if (src.ranges.empty()) {
		src.ranges.push_back(RangeState{.top_note = kOpenTopNote});
	}
	return src.ranges.front();
}

void set_osc_type(SourceState& src, SourceReading& reading, OscType type) {
	if (type == OscType::Sample) {
		change_range_kind(src, reading, false);
	}
	else if (type == OscType::Wavetable) {
		change_range_kind(src, reading, true);
	}
	src.osc_type = type;
}

SampleRepeatMode repeat_mode_of(const Value& value) {
	const int32_t mode = std::clamp(int_or_zero(value), 0, static_cast<int32_t>(SampleRepeatMode::Stretch));
	return static_cast<SampleRepeatMode>(mode);
}

/// A zone in samples, into @p range.
void read_zone(const Value& zone, RangeState& range, bool reset_positions) {
	if (reset_positions) {
		range.start_pos = 0;
		range.end_pos = 0;
	}
	if (!zone.is_map()) {
		return;
	}
	for (const auto& [key, value] : zone.entries()) {
		if (key == "startSamplePos") {
			range.start_pos =
			    static_cast<uint64_t>(static_cast<int64_t>(int_or_zero(value))); // a 32-bit file value, sign-extended
		}
		else if (key == "endSamplePos") {
			range.end_pos = static_cast<uint64_t>(static_cast<int64_t>(int_or_zero(value)));
		}
		else if (key == "startLoopPos") {
			range.loop_start_pos = static_cast<uint32_t>(int_or_zero(value));
		}
		else if (key == "endLoopPos") {
			range.loop_end_pos = static_cast<uint32_t>(int_or_zero(value));
		}
	}
}

std::expected<void, plugin::StateError> read_ranges(const Value& list, SourceState& src, bool refuse_duplicates) {
	const bool wavetable = src.osc_type == OscType::Wavetable;
	for (const serialization::NamedChild& child : serialization::children(list)) {
		if ((child.name != "sampleRange" && child.name != "wavetableRange") || !child.node->is_map()) {
			continue;
		}
		RangeState range{.top_note = kOpenTopNote};
		for (const auto& [key, value] : child.node->entries()) {
			if (key == "fileName") {
				range.file_path = std::string(text_of(value));
			}
			else if (key == "rangeTopNote") {
				range.top_note = static_cast<int16_t>(int_or_zero(value));
			}
			else if (!wavetable && key == "zone") {
				read_zone(value, range, false);
			}
			else if (!wavetable && key == "transpose") {
				range.transpose = static_cast<int16_t>(int_or_zero(value));
			}
			else if (!wavetable && key == "cents") {
				range.cents = cents_of(value);
			}
		}
		auto at = std::ranges::upper_bound(src.ranges, range.top_note, {}, &RangeState::top_note);
		if (refuse_duplicates && at != src.ranges.begin() && std::prev(at)->top_note == range.top_note) {
			return std::unexpected(plugin::StateError::DuplicateRange);
		}
		src.ranges.insert(at, std::move(range));
	}
	return {};
}

/// The hex bytes of a DX7 patch, into @p patch.
void read_patch_bytes(std::string_view hex_text, DxPatchState& patch) {
	const auto nibble = [](char c) -> int {
		if (c >= '0' && c <= '9') {
			return c - '0';
		}
		return c >= 'A' && c <= 'F' ? c - 'A' + 10 : c - 'a' + 10;
	};
	for (size_t b = 0; b < patch.params.size() && 2 * b + 1 < hex_text.size(); b++) {
		patch.params[b] = static_cast<uint8_t>((nibble(hex_text[2 * b]) << 4) | nibble(hex_text[2 * b + 1]));
	}
}

// An oscillator element read back, one branch per key and per legacy form:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
std::expected<void, plugin::StateError> read_source(const Value& osc, FlatSoundState& state, size_t s,
                                                    SourceReading& reading) {
	SourceState& src = state.sources[s];
	if (!osc.is_map()) {
		return {};
	}
	for (const auto& [key, value] : osc.entries()) {
		if (key == "type") {
			const OscType type = parse_osc_type(text_of(value));
			if (type == OscType::Dx7) {
				// The DX7 is a sound's engine, not an oscillator: tools/deluge-upgrade converts the released form
				return std::unexpected(plugin::StateError::LegacyForm);
			}
			set_osc_type(src, reading, type);
		}
		else if (key == "transpose") {
			src.transpose = static_cast<int16_t>(int_or_zero(value));
		}
		else if (key == "cents") {
			src.cents = cents_of(value);
		}
		else if (key == "loopMode") {
			src.repeat_mode = repeat_mode_of(value);
		}
		else if (key == "oscillatorSync") {
			state.oscillator_sync = int_or_zero(value) != 0;
		}
		else if (key == "reversed") {
			src.reversed = int_or_zero(value) != 0;
		}
		else if (key == "timeStretchEnable") {
			src.pitch_and_speed_independent = int_or_zero(value) != 0;
		}
		else if (key == "timeStretchAmount") {
			src.time_stretch_amount = static_cast<int8_t>(int_or_zero(value));
		}
		else if (key == "linearInterpolation") {
			if (int_or_zero(value) != 0) {
				src.interpolation_mode = plugin::InterpolationMode::Linear;
			}
		}
		else if (key == "retrigPhase") {
			state.osc_retrigger_phase[s] = static_cast<uint32_t>(int_or_zero(value));
		}
		else if (key == "fileName") {
			first_range(src).file_path = std::string(text_of(value));
		}
		else if (key == "zone") {
			read_zone(value, first_range(src), true);
		}
		else if (key == "sampleRanges" || key == "wavetableRanges") {
			src.ranges.clear(); // the list is every range the source has, the one switching its type made included
			if (auto read = read_ranges(value, src, reading.refuse_duplicates); !read) {
				return read;
			}
		}
	}
	return {};
}

/// The DX7 engine's entry read back.
void read_dx7(const Value& entry, Dx7FileState& dx7) {
	if (!entry.is_map()) {
		return;
	}
	const auto patch = [&dx7] -> DxPatchState& {
		if (!dx7.patch) {
			dx7.patch.emplace(DxPatchState{.params = kDx7InitVoice});
		}
		return *dx7.patch;
	};
	for (const auto& [key, value] : entry.entries()) {
		if (key == "transpose") {
			dx7.transpose = static_cast<int16_t>(int_or_zero(value));
		}
		else if (key == "cents") {
			dx7.cents = cents_of(value);
		}
		else if (key == "retrigPhase") {
			dx7.retrigger_phase = static_cast<uint32_t>(int_or_zero(value));
		}
		else if (key == "patch") {
			read_patch_bytes(text_of(value), patch());
		}
		else if (key == "engineMode") {
			patch().engine_mode = static_cast<uint8_t>(int_or_zero(value));
		}
		else if (key == "randomDetune") {
			patch().random_detune = int_or_zero(value);
		}
	}
}

void read_modulator(const Value& modulator, FlatSoundState& state, size_t m) {
	if (!modulator.is_map()) {
		return;
	}
	for (const auto& [key, value] : modulator.entries()) {
		if (key == "transpose") {
			state.modulator_transpose[m] = static_cast<int16_t>(state.modulator_transpose[m] + int_or_zero(value));
		}
		else if (key == "cents") {
			state.modulator_cents[m] = cents_of(value);
		}
		else if (key == "retrigPhase") {
			state.modulator_retrigger_phase[m] = static_cast<uint32_t>(int_or_zero(value));
		}
		else if (m == 1 && key == "toModulator1") {
			state.modulator1_to_modulator0 = int_or_zero(value) != 0;
		}
	}
}

/// An envelope's settings read from its entry: an unknown mode is ADSR and a curve past its range is clamped, as main
/// reads them.
synth::EnvelopeState read_envelope(const Value& entry) {
	synth::EnvelopeState e;
	if (!entry.is_map()) {
		return e;
	}
	for (const auto& [key, value] : entry.entries()) {
		if (key == "mode") {
			e.mode = synth::envelope_mode_from(text_of(value));
		}
		else if (key == "curve") {
			e.curve = synth::EnvelopeState::clamped_curve(int_or_zero(value));
		}
		else if (key == "follow") {
			e.follow = synth::envelope_follow_from(text_of(value));
		}
	}
	return e;
}

void read_lfo(const Value& lfo, FlatSoundState& state, size_t l, const plugin::CodecContext& context) {
	state.lfo_sync_type[l] = plugin::SyncType::Even;
	state.lfo_sync_level[l] = plugin::SyncLevel::None;
	if (!lfo.is_map()) {
		return;
	}
	for (const auto& [key, value] : lfo.entries()) {
		if (key == "type") {
			state.lfo_wave_type[l] = parse_lfo_type(text_of(value));
		}
		else if (key == "syncType") {
			state.lfo_sync_type[l] = plugin::sync_type_from(int_or_zero(value));
		}
		else if (key == "syncLevel") {
			state.lfo_sync_level[l] = static_cast<plugin::SyncLevel>(
			    plugin::sync_level_from_file(int_or_zero(value), context.input_tick_magnitude));
		}
	}
}

Value dump_range(const RangeState& range) {
	auto map = Value::make_map();
	map.set("topNote", number(range.top_note));
	map.set("filePath", text(range.file_path));
	map.set("startPos", Value::make_integer(static_cast<int64_t>(range.start_pos)));
	map.set("endPos", Value::make_integer(static_cast<int64_t>(range.end_pos)));
	map.set("loopStartPos", Value::make_integer(range.loop_start_pos));
	map.set("loopEndPos", Value::make_integer(range.loop_end_pos));
	map.set("transpose", number(range.transpose));
	map.set("cents", number(range.cents));
	return map;
}

} // namespace

namespace {

/// Read @p element into @p state; @p file_read says it is a file's read, whose own normalisations it applies.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
std::expected<void, plugin::StateError> decode_impl(const Value& element, FlatSoundState& state,
                                                    const plugin::CodecContext& context, bool file_read) {
	if (!element.is_map()) {
		return std::unexpected(plugin::StateError::NotAMap);
	}
	// What reading a sound always starts with, whatever the file holds.
	state.modulator_transpose[1] = 0;
	state.osc_retrigger_phase = {};
	state.dx7.retrigger_phase = 0; // as an oscillator's, which the DX7's entry carries over
	state.modulator_retrigger_phase = {};
	std::array<SourceReading, 2> reading{SourceReading{.refuse_duplicates = file_read},
	                                     SourceReading{.refuse_duplicates = file_read}};

	for (const auto& [key, value] : element.entries()) {
		if (key == "osc1" || key == "osc2") {
			if (auto read = read_source(value, state, key == "osc1" ? 0 : 1, reading[key == "osc1" ? 0 : 1]); !read) {
				return read;
			}
		}
		else if (key == "mode") {
			state.synth_mode = parse_synth_mode(text_of(value));
		}
		else if (key == "dx7") {
			read_dx7(value, state.dx7);
		}
		else if (key == "modulator1" || key == "modulator2") {
			read_modulator(value, state, key == "modulator1" ? 0 : 1);
		}
		else if (key == "transpose") {
			state.transpose = static_cast<int16_t>(int_or_zero(value));
		}
		else if (key == "cents") {
			state.cents = cents_of(value);
		}
		else if (key == "unison") {
			if (value.is_map()) {
				for (const auto& [unison_key, unison_value] : value.entries()) {
					if (unison_key == "num") {
						// A sound plays one voice at least: a file's 0 reads as 1 (main #5385)
						state.num_unison =
						    static_cast<uint8_t>(std::clamp(int_or_zero(unison_value), 1, kMaxUnisonVoices));
					}
					else if (unison_key == "detune") {
						state.unison_detune =
						    static_cast<int8_t>(std::clamp(int_or_zero(unison_value), 0, kMaxUnisonDetune));
					}
					else if (unison_key == "spread") {
						state.unison_stereo_spread =
						    static_cast<uint8_t>(std::clamp(int_or_zero(unison_value), 0, kMaxUnisonSpread));
					}
				}
			}
		}
		else if (key.size() == 4 && key.starts_with("lfo") && key[3] >= '1' && key[3] <= '4') {
			read_lfo(value, state, static_cast<size_t>(key[3] - '1'), context);
		}
		else if (const std::optional<size_t> e = envelope_index(key)) {
			state.envelopes[*e] = read_envelope(value);
		}
		else if (key == "polyphonic") {
			state.polyphonic = parse_polyphony_mode(text_of(value));
		}
		else if (key == "maxVoices") {
			// 0 plays as 1 (each note culls the rest), so it reads as 1.
			state.max_voice_count =
			    static_cast<uint8_t>(std::clamp(int_or_zero(value), 1, setting_rows::kMaxVoicesOff));
		}
		else if (key == "voicePriority") {
			state.voice_priority = plugin::voice_priority_from(int_or_zero(value));
		}
	}
	// A DX7 read without its own patch plays the init voice, as released firmware gave one
	if (state.synth_mode == SynthMode::Dx7 && !state.dx7.patch) {
		state.dx7.patch.emplace(DxPatchState{.params = kDx7InitVoice});
	}
	// What finishing a read does to each source: FM plays sines, ring modulation takes nothing past a wavetable, and a
	// sample source's own transpose and cents move into each of its ranges.
	for (SourceState& src : state.sources) {
		if (state.synth_mode == SynthMode::Fm) {
			src.osc_type = OscType::Sine;
		}
		else if (state.synth_mode == SynthMode::Ringmod && file_read) {
			src.osc_type = std::min(src.osc_type, OscType::Wavetable);
		}
		if (state.synth_mode != SynthMode::Fm && src.osc_type == OscType::Sample) {
			for (RangeState& range : src.ranges) {
				range.transpose = static_cast<int16_t>(range.transpose + src.transpose);
				range.cents = static_cast<int8_t>(std::clamp(range.cents + src.cents, -kMaxCents, kMaxCents));
			}
			src.transpose = 0;
			src.cents = 0;
		}
	}
	// A range holds a zone and tuning only in a sample source.
	for (SourceState& src : state.sources) {
		if (src.osc_type != OscType::Sample) {
			for (RangeState& range : src.ranges) {
				range = RangeState{.top_note = range.top_note, .file_path = std::move(range.file_path)};
			}
		}
	}
	deluge::effects::decode(element, state.effects, context);
	return {};
}

/// The entries of an oscillator's element that hold its ranges.
constexpr std::array<std::string_view, 4> kRangeKeys{"fileName", "zone", "sampleRanges", "wavetableRanges"};

/// Whether oscillator elements @p a and @p b hold the same ranges.
bool same_range_elements(const Value* a, const Value* b) {
	for (std::string_view key : kRangeKeys) {
		const Value* in_a = a != nullptr ? a->find(key) : nullptr;
		const Value* in_b = b != nullptr ? b->find(key) : nullptr;
		if ((in_a == nullptr) != (in_b == nullptr)
		    || (in_a != nullptr && !serialization::first_difference(*in_a, *in_b).empty())) {
			return false;
		}
	}
	return true;
}

/// The part of @p state the entry @p key of a sound element writes, copied from @p from.
void keep_entry(std::string_view key, FlatSoundState& state, const FlatSoundState& from) {
	if (key == "polyphonic") {
		state.polyphonic = from.polyphonic;
	}
	else if (key == "voicePriority") {
		state.voice_priority = from.voice_priority;
	}
	else if (key == "mode") {
		state.synth_mode = from.synth_mode;
	}
	else if (key == "transpose") {
		state.transpose = from.transpose;
	}
	else if (key == "cents") {
		state.cents = from.cents;
	}
	else if (key == "maxVoices") {
		state.max_voice_count = from.max_voice_count;
	}
	else if (key == "dx7") {
		state.dx7 = from.dx7;
	}
	else if (key == "osc1" || key == "osc2") {
		const size_t s = key == "osc1" ? 0 : 1;
		state.sources[s] = from.sources[s];
		state.osc_retrigger_phase[s] = from.osc_retrigger_phase[s];
		if (s == 1) {
			state.oscillator_sync = from.oscillator_sync;
		}
	}
	else if (key.starts_with("lfo")) {
		const size_t l = static_cast<size_t>(key[3] - '1');
		state.lfo_wave_type[l] = from.lfo_wave_type[l];
		state.lfo_sync_type[l] = from.lfo_sync_type[l];
		state.lfo_sync_level[l] = from.lfo_sync_level[l];
	}
	else if (const std::optional<size_t> e = envelope_index(key)) {
		state.envelopes[*e] = from.envelopes[*e];
	}
	else if (key == "modulator1" || key == "modulator2") {
		const size_t m = key == "modulator1" ? 0 : 1;
		state.modulator_transpose[m] = from.modulator_transpose[m];
		state.modulator_cents[m] = from.modulator_cents[m];
		state.modulator_retrigger_phase[m] = from.modulator_retrigger_phase[m];
		if (m == 1) {
			state.modulator1_to_modulator0 = from.modulator1_to_modulator0;
		}
	}
	else if (key == "unison") {
		state.num_unison = from.num_unison;
		state.unison_detune = from.unison_detune;
		state.unison_stereo_spread = from.unison_stereo_spread;
	}
	else if (deluge::effects::is_effect_key(key)) {
		deluge::effects::keep_effect_entry(key, state.effects, from.effects);
	}
}

} // namespace

std::expected<void, plugin::StateError> decode(const Value& element, SoundState& state,
                                               const plugin::CodecContext& context) {
	FlatSoundState flat = to_flat(state);
	auto result = decode(element, flat, context);
	state = to_record(flat);
	return result;
}

std::expected<void, plugin::StateError> decode(const Value& element, FlatSoundState& state,
                                               const plugin::CodecContext& context) {
	return decode_impl(element, state, context, /*file_read=*/true);
}

void keep_unwritten(FlatSoundState& state, const FlatSoundState& from) {
	if (state.synth_mode == SynthMode::Dx7) {
		// The DX7 writes nothing of the slots it parks, nor FM's modulators
		state.sources = from.sources;
		state.osc_retrigger_phase = from.osc_retrigger_phase;
		state.oscillator_sync = from.oscillator_sync;
		state.modulator_transpose = from.modulator_transpose;
		state.modulator_cents = from.modulator_cents;
		state.modulator_retrigger_phase = from.modulator_retrigger_phase;
		state.modulator1_to_modulator0 = from.modulator1_to_modulator0;
		return;
	}
	state.dx7 = from.dx7; // written only while the DX7 plays
	const bool fm = state.synth_mode == SynthMode::Fm;
	if (!fm) {
		state.modulator_transpose = from.modulator_transpose;
		state.modulator_cents = from.modulator_cents;
		state.modulator_retrigger_phase = from.modulator_retrigger_phase;
		state.modulator1_to_modulator0 = from.modulator1_to_modulator0;
	}
	for (size_t s = 0; s < state.sources.size(); s++) {
		SourceState& src = state.sources[s];
		const SourceState& old = from.sources[s];
		const auto keep_playback = [&] {
			src.repeat_mode = old.repeat_mode;
			src.reversed = old.reversed;
			src.pitch_and_speed_independent = old.pitch_and_speed_independent;
			src.time_stretch_amount = old.time_stretch_amount;
			src.interpolation_mode = old.interpolation_mode;
		};
		if (fm) {
			src.osc_type = old.osc_type;
			keep_playback();
			src.ranges = old.ranges;
			continue;
		}
		if (src.osc_type == OscType::Sample) {
			// A sample source's own tuning: the file holds its ranges', and reading folds the source's into them.
			src.transpose = old.transpose;
			src.cents = old.cents;
			state.osc_retrigger_phase[s] = from.osc_retrigger_phase[s];
			if (s == 1) {
				state.oscillator_sync = from.oscillator_sync;
			}
			continue;
		}
		keep_playback();
		if (src.osc_type != OscType::Wavetable) {
			src.ranges = old.ranges;
		}
	}
}

// Entry by entry: an unchanged one keeps the current state's, a changed one is read, with its legacy leaves kept:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
std::expected<FlatSlotChange, plugin::StateError> decode_change(const Value& element, const Value& previous,
                                                                const FlatSoundState& current,
                                                                const plugin::CodecContext& context) {
	FlatSlotChange change; // from a new synth's state
	FlatSoundState& decoded = change.state;
	if (auto read = decode_impl(element, decoded, context, /*file_read=*/false); !read) {
		return std::unexpected(read.error());
	}
	keep_unwritten(decoded, current);
	// An entry the element holds as the previous slot did is the current state's, whatever a file read of it would
	// make: a legacy zone, a sync level the tick magnitude cannot write. Only a changed entry is read.
	std::array<bool, 2> source_kept{}; // an unchanged oscillator entry keeps its whole source, ranges included
	for (std::string_view key : kStateKeys) {
		if (!is_state_key(key)) {
			continue; // the host's entry: the state holds nothing of it to change
		}
		const serialization::Value* held = element.find(key);
		const serialization::Value* written = previous.find(key);
		const bool unchanged =
		    (held == nullptr && written == nullptr)
		    || (held != nullptr && written != nullptr && serialization::first_difference(*held, *written).empty());
		if (!unchanged) {
			change.changed.push_back(key);
		}
		if (unchanged) {
			keep_entry(key, decoded, current);
			if (key == "osc1" || key == "osc2") {
				source_kept[key == "osc1" ? 0 : 1] = true;
			}
		}
		else if (key.starts_with("lfo") && held != nullptr && written != nullptr) {
			// One leaf of an LFO changing leaves its others as they are: a sync level the magnitude cannot write
			// is not re-read because the LFO's type moved.
			const size_t l = static_cast<size_t>(key[3] - '1');
			const auto same = [&](std::string_view leaf) {
				const serialization::Value* a = held->find(leaf);
				const serialization::Value* b = written->find(leaf);
				return a != nullptr && b != nullptr && serialization::first_difference(*a, *b).empty();
			};
			if (same("type")) {
				decoded.lfo_wave_type[l] = current.lfo_wave_type[l];
			}
			if (same("syncType")) {
				decoded.lfo_sync_type[l] = current.lfo_sync_type[l];
			}
			if (same("syncLevel")) {
				decoded.lfo_sync_level[l] = current.lfo_sync_level[l];
			}
		}
	}
	// A changed oscillator whose ranges are the current ones as its new type writes them carries them over whole,
	// unless they became the other kind (sample to wavetable, or back), which keeps only their top notes.
	for (size_t s = 0; s < decoded.sources.size(); s++) {
		const OscType type = decoded.sources[s].osc_type;
		const OscType was = current.sources[s].osc_type;
		const std::string_view key = s == 0 ? "osc1" : "osc2";
		const bool ranged = type == OscType::Sample || type == OscType::Wavetable;
		const bool other_kind = (was == OscType::Sample || was == OscType::Wavetable) && was != type;
		if (source_kept[s] || decoded.synth_mode == SynthMode::Fm || decoded.synth_mode == SynthMode::Dx7 || !ranged
		    || other_kind) {
			continue;
		}
		FlatSoundState carried = current;
		carried.synth_mode = decoded.synth_mode;
		carried.sources[s].osc_type = type;
		if (same_range_elements(element.find(key), encode(to_record(carried), context).find(key))) {
			decoded.sources[s].ranges = current.sources[s].ranges;
		}
	}
	return change;
}

namespace {

/// @p tree with the leaf at @p path (a/b/c) set to @p leaf, in place or appended where it was absent.
void set_leaf(Value& tree, std::string_view path, Value leaf) {
	const size_t slash = path.find('/');
	const std::string_view key = path.substr(0, slash);
	if (slash == std::string_view::npos) {
		tree.replace_or_append(key, std::move(leaf));
		return;
	}
	if (tree.find_mut(key) == nullptr) {
		tree.replace_or_append(key, Value::make_map());
	}
	set_leaf(*tree.find_mut(key), path.substr(slash + 1), std::move(leaf));
}

} // namespace

namespace {

/// dump_state() of @p record, whose flat layout is @p state: its encoding's entries, then every field by name.
Value dump_flat(const SoundState& record, const FlatSoundState& state) {
	// The effects are compared on their own (their defaults are the song's, not the instrument's).
	Value map = Value::make_map();
	for (const auto& [key, value] : encode(record, {.input_tick_magnitude = 1}).entries()) {
		if (!deluge::effects::is_effect_key(key)) {
			map.set(key, value);
		}
	}
	map.set("voicePriorityIndex", number(std::to_underlying(state.voice_priority)));
	map.set("oscillatorSync", number(state.oscillator_sync ? 1 : 0));
	map.set("syncTypes", text(deluge::base::text::int_text(std::to_underlying(state.lfo_sync_type[0])) + ","
	                          + deluge::base::text::int_text(std::to_underlying(state.lfo_sync_type[1])) + ","
	                          + deluge::base::text::int_text(std::to_underlying(state.lfo_sync_type[2])) + ","
	                          + deluge::base::text::int_text(std::to_underlying(state.lfo_sync_type[3]))));
	map.set("modulatorTranspose", text(deluge::base::text::int_text(state.modulator_transpose[0]) + ","
	                                   + deluge::base::text::int_text(state.modulator_transpose[1])));
	map.set("modulatorCents", text(deluge::base::text::int_text(state.modulator_cents[0]) + ","
	                               + deluge::base::text::int_text(state.modulator_cents[1])));
	map.set("modulatorPhases", text(deluge::base::text::int_text(state.modulator_retrigger_phase[0]) + ","
	                                + deluge::base::text::int_text(state.modulator_retrigger_phase[1])));
	map.set("toModulator1", number(state.modulator1_to_modulator0 ? 1 : 0));
	for (size_t s = 0; s < state.sources.size(); s++) {
		const SourceState& src = state.sources[s];
		auto source = Value::make_map();
		source.set("oscType", text(to_string(src.osc_type)));
		source.set("transpose", number(src.transpose));
		source.set("cents", number(src.cents));
		source.set("repeatMode", number(std::to_underlying(src.repeat_mode)));
		source.set("timeStretchAmount", number(src.time_stretch_amount));
		source.set("interpolation", number(std::to_underlying(src.interpolation_mode)));
		source.set("pitchAndSpeedIndependent", number(src.pitch_and_speed_independent ? 1 : 0));
		source.set("reversed", number(src.reversed ? 1 : 0));
		auto ranges = Value::make_array();
		for (const RangeState& range : src.ranges) {
			ranges.append(dump_range(range));
		}
		source.set("ranges", std::move(ranges));
		map.set("source" + deluge::base::text::int_text(s + 1), std::move(source));
	}
	return map;
}

/// @p change composed into a record's.
std::expected<SlotChange, plugin::StateError> composed(std::expected<FlatSlotChange, plugin::StateError> change) {
	return std::move(change).transform([](FlatSlotChange flat) {
		return SlotChange{.state = to_record(flat.state), .changed = std::move(flat.changed)};
	});
}

} // namespace

std::expected<SlotChange, plugin::StateError> decode_change(const Value& element, const Value& previous,
                                                            const SoundState& current,
                                                            const plugin::CodecContext& context) {
	return composed(decode_change(element, previous, to_flat(current), context));
}

std::expected<SlotChange, plugin::StateError> with_setting(const SoundState& state, std::string_view path,
                                                           const serialization::Value& value,
                                                           const plugin::CodecContext& context) {
	const std::string_view key = path.substr(0, path.find('/'));
	// The slot as far as this write reads it: the entry it changes, and the mode its reading may depend on. Every other
	// entry is absent from both, so it compares equal and keeps the state's value.
	Value previous = Value::make_map();
	for (const std::string_view k : {key, std::string_view{"mode"}}) {
		if (previous.find(k) == nullptr) {
			if (std::optional<Value> entry = encode_entry(state, k, context)) {
				previous.set(std::string(k), std::move(*entry));
			}
		}
	}
	Value element = previous;
	Value leaf = value;
	if (path.ends_with("/syncLevel")) { // a sync level is written relative to the slot's magnitude
		leaf = number(plugin::sync_level_to_file(int_or_zero(value), context.input_tick_magnitude));
	}
	set_leaf(element, path, std::move(leaf));
	return decode_change(element, previous, state, context);
}

std::vector<std::string_view> differing_entries(const SoundState& a, const SoundState& b,
                                                const plugin::CodecContext& context) {
	std::vector<std::string_view> keys;
	for (const std::string_view key : kStateKeys) {
		const std::optional<Value> ea = encode_entry(a, key, context);
		const std::optional<Value> eb = encode_entry(b, key, context);
		if (ea.has_value() != eb.has_value() || (ea && !(*ea == *eb))) {
			keys.push_back(key);
		}
	}
	return keys;
}

std::expected<SlotChange, plugin::StateError> change_to(const SoundState& state, const SoundState& next,
                                                        std::span<const std::string_view> keys,
                                                        const plugin::CodecContext& context) {
	Value previous = Value::make_map();
	Value element = Value::make_map();
	const auto add = [&](std::string_view key) {
		if (previous.find(key) != nullptr || element.find(key) != nullptr) {
			return;
		}
		if (std::optional<Value> was = encode_entry(state, key, context)) {
			previous.set(std::string(key), std::move(*was));
		}
		if (std::optional<Value> now = encode_entry(next, key, context)) {
			element.set(std::string(key), std::move(*now));
		}
	};
	for (const std::string_view key : keys) {
		add(key);
	}
	add("mode"); // a source's and a modulator's reading depends on it
	return decode_change(element, previous, state, context);
}

std::expected<SoundState, plugin::StateError> decode_onto(const Value& element, const SoundState& current,
                                                          const plugin::CodecContext& context) {
	return decode_change(element, encode(current, context), current, context).transform([](SlotChange change) {
		return std::move(change.state);
	});
}

serialization::Value dump_state(const SoundState& state) {
	return dump_flat(state, to_flat(state));
}

void settle_as_written(SoundState& state, const FirmwareVersion& firmware) {
	if (synth_mode(state) == SynthMode::Fm
	    && firmware < FirmwareVersion::community({.major = 1, .minor = 2, .patch = 0})) {
		sound_effects(state).filter.hpf_mode = effects::HpfMode::Off;
		sound_effects(state).filter.lpf_mode = effects::LpfMode::Off;
	}
}

bool target_is_live(const plugin::StateHandle& state, plugin::ParamId target) {
	const SoundState* sound = state.as<DelugeSynth>();
	return sound == nullptr || target_is_live(synth_mode(*sound), target);
}

} // namespace deluge::instruments::classic
