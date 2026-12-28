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

#include "instruments/classic/settings.h"
#include "instruments/classic/composed_state.h"
#include "instruments/classic/record_edit.h"
#include "instruments/classic/setting_rows.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"

#include "plugin/settings.h"

#include "effects/settings.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/words.h"
#include "plugin/types/arp.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "plugin/types/voice_priority.h"
#include "serialization/tree.h"
import deluge.serialization.value;
#include "synth/modulation/envelope_state.h"
#include "synth/modulation/lfo_state.h"
#include "synth/sources/source_state.h"
#include "synth/voice/voicing_state.h"

import std.compat;

namespace deluge::instruments::classic {

namespace {
/// The menu-time tables: read when a menu or an Edit looks a setting up, never by the audio tier or an interrupt.
/// The device image places this namespace's data in SDRAM (linker/sdram_sections.x matches its name).
inline namespace menu_tables {

using namespace setting_rows;

using Answer = std::optional<serialization::Value>;

Answer number(int64_t n) {
	return serialization::Value::make_integer(n);
}

Answer flag(bool on) {
	return number(on ? 1 : 0);
}

Answer word(std::string_view text) {
	return serialization::Value::make_text(std::string(text));
}

/// A retrigger phase as a file writes it: the 32-bit phase as a signed integer.
Answer phase(uint32_t value) {
	return number(static_cast<int32_t>(value));
}

/// The digit after a family's prefix as an index from 0, or nothing when @p path has no `<digit>/` there.
std::optional<size_t> index_after(std::string_view path, size_t at, char last) {
	if (path.size() <= at + 1 || path[at] < '1' || path[at] > last || path[at + 1] != '/') {
		return std::nullopt;
	}
	return static_cast<size_t>(path[at] - '1');
}

/// The instrument's rows, then its effects'.
constexpr auto kAllRows = [] {
	std::array<plugin::SettingInfo, kRows.size() + effects::kEffectSettings.size()> all{};
	std::ranges::copy(kRows, all.begin());
	std::ranges::copy(effects::kEffectSettings, all.begin() + kRows.size());
	return all;
}();
static_assert(plugin::conditions_are_valid(kAllRows));
static_assert(plugin::mappings_are_valid(kAllRows));

} // namespace menu_tables
} // namespace

const std::span<const plugin::SettingInfo> kSettings{kAllRows};
const std::span<const plugin::SettingInfo> kClipScopedSettings{plugin::kArpSettingRows};

std::optional<serialization::Value> canonical_setting(std::string_view path, const serialization::Value& value) {
	if (!check_setting(path, value)) {
		return std::nullopt;
	}
	if (plugin::find_setting(kSettings, path)->kind == Integer) {
		const auto whole = plugin::whole_number(*serialization::text_of(&value));
		return whole ? std::optional{serialization::Value::make_integer(*whole)} : std::nullopt;
	}
	return value;
}

namespace {

int32_t int_or_zero(const serialization::Value& value) {
	return serialization::int_of(&value).value_or(0);
}

} // namespace

bool check_setting(std::string_view path, const serialization::Value& value) {
	return plugin::check_setting(kSettings, path, value);
}

namespace {

// The rows' readers and writers, over a sound's record through its readers and its record edits.

Answer top_level_value(const SoundState& state, std::string_view path) {
	const synth::VoicingState v = voicing(state);
	if (path == "polyphonic") {
		return word(to_string(v.polyphony));
	}
	if (path == "voicePriority") {
		return number(std::to_underlying(v.priority));
	}
	if (path == "mode") {
		return word(to_string(synth_mode(state)));
	}
	if (path == "transpose") {
		return number(v.master.transpose);
	}
	if (path == "cents") {
		return number(v.master.cents);
	}
	if (path == "maxVoices") {
		return number(v.max_voices);
	}
	return std::nullopt;
}

// One branch per oscillator key, each read where the source's kind and the engine say it applies:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
Answer oscillator_value(const SoundState& state, std::string_view path, bool held) {
	const std::optional<size_t> s = index_after(path, 3, '2');
	if (!s) {
		return std::nullopt;
	}
	const auto id = static_cast<SourceId>(*s);
	const OscType type = source_type(state, id);
	const SamplePlayback playback = sample_playback(state, id);
	const std::string_view rest = path.substr(5);
	const bool fm = !held && synth_mode(state) == SynthMode::Fm;
	const bool sample = held || type == OscType::Sample;
	const bool input = held || type == OscType::InputL || type == OscType::InputR || type == OscType::InputStereo;
	if (rest == "linearInterpolation") {
		return !fm && (sample || input) ? flag(playback.interpolation == plugin::InterpolationMode::Linear)
		                                : std::nullopt;
	}
	if (rest == "loopMode" || rest == "reversed" || rest == "timeStretchEnable" || rest == "timeStretchAmount") {
		if (fm || !sample) {
			return std::nullopt;
		}
		if (rest == "loopMode") {
			return number(std::to_underlying(playback.repeat_mode));
		}
		if (rest == "reversed") {
			return flag(playback.reversed);
		}
		if (rest == "timeStretchEnable") {
			return flag(playback.pitch_and_speed_independent);
		}
		return number(playback.time_stretch_amount);
	}
	if (rest == "type") {
		return fm ? std::nullopt : word(to_string(type));
	}
	if (rest == "transpose" || rest == "cents") {
		if (!held && !fm && sample) {
			return std::nullopt; // a sample source's tuning is its ranges'
		}
		const Tuning tuning = source_tuning(state, id);
		return rest == "transpose" ? number(tuning.transpose) : number(tuning.cents);
	}
	if (rest == "retrigPhase") {
		return phase(phase_word(source_retrigger(state, id)));
	}
	if (rest == "oscillatorSync" && *s == 1) {
		return flag(oscillator_sync(state));
	}
	return std::nullopt;
}

Answer lfo_value(const SoundState& state, std::string_view path) {
	const std::optional<size_t> l = index_after(path, 3, '4');
	if (!l) {
		return std::nullopt;
	}
	const synth::LfoState lfo_state = lfo(state, *l);
	const std::string_view rest = path.substr(5);
	if (rest == "type") {
		return word(to_string(lfo_state.shape));
	}
	if (rest == "syncLevel") {
		return number(plugin::index_of(lfo_state.sync_level));
	}
	if (rest == "syncType") {
		return number(std::to_underlying(lfo_state.sync_type));
	}
	return std::nullopt;
}

/// The envelope an `envelope<n>Settings/` path names, and the rest of the path; nullopt for any other path.
std::optional<std::pair<size_t, std::string_view>> envelope_path(std::string_view path) {
	constexpr std::string_view kHead = "envelope";
	constexpr std::string_view kTail = "Settings/";
	if (!path.starts_with(kHead) || path.size() <= kHead.size() + kTail.size() || path[kHead.size()] < '1'
	    || path[kHead.size()] > '4' || path.substr(kHead.size() + 1, kTail.size()) != kTail) {
		return std::nullopt;
	}
	return std::pair{static_cast<size_t>(path[kHead.size()] - '1'), path.substr(kHead.size() + 1 + kTail.size())};
}

Answer envelope_value(const SoundState& state, std::string_view path) {
	const auto at = envelope_path(path);
	if (!at) {
		return std::nullopt;
	}
	const synth::EnvelopeState e = envelope(state, at->first);
	if (at->second == "mode") {
		return word(synth::to_string(e.mode));
	}
	if (at->second == "curve") {
		return number(e.curve);
	}
	if (at->second == "follow") {
		return word(synth::to_string(e.follow));
	}
	return std::nullopt;
}

Answer modulator_value(const SoundState& state, std::string_view path, bool held) {
	const std::optional<size_t> m = index_after(path, 9, '2');
	if (!m || (!held && synth_mode(state) != SynthMode::Fm)) {
		return std::nullopt; // only FM writes its modulators
	}
	const synth::Pitch pitch = modulators(state)[*m];
	const std::string_view rest = path.substr(11);
	if (rest == "transpose") {
		return number(pitch.tuning.transpose);
	}
	if (rest == "cents") {
		return number(pitch.tuning.cents);
	}
	if (rest == "retrigPhase") {
		return phase(phase_word(pitch.retrigger));
	}
	if (rest == "toModulator1" && *m == 1) {
		return flag(modulator1_to_modulator0(state));
	}
	return std::nullopt;
}

/// The DX7's pitch, read in DX7 mode (or @p held, whatever the mode).
Answer dx7_value(const SoundState& state, std::string_view path, bool held) {
	if (!held && synth_mode(state) != SynthMode::Dx7) {
		return std::nullopt;
	}
	const synth::Pitch pitch = dx7_pitch(state);
	const std::string_view rest = path.substr(4);
	if (rest == "transpose") {
		return number(pitch.tuning.transpose);
	}
	if (rest == "cents") {
		return number(pitch.tuning.cents);
	}
	if (rest == "retrigPhase") {
		return phase(phase_word(pitch.retrigger));
	}
	return std::nullopt;
}

Answer unison_value(const SoundState& state, std::string_view path) {
	const synth::UnisonState u = unison(state);
	const std::string_view rest = path.substr(7);
	if (rest == "num") {
		return number(u.count);
	}
	if (rest == "detune") {
		return number(u.detune);
	}
	if (rest == "spread") {
		return number(u.spread);
	}
	return std::nullopt;
}

/// A row's answer, by the family its path's prefix names (an effect's row by the effects' own reader).
Answer any_value(const SoundState& state, std::string_view path, bool held = false) {
	const SettingInfo* row = plugin::find_setting(kSettings, path);
	if (row == nullptr || row->kind == Structured) {
		return std::nullopt;
	}
	if (plugin::find_setting(effects::kEffectSettings, path) != nullptr) {
		return effects::effect_setting_value(sound_effects(state), path);
	}
	if (path.starts_with("osc")) {
		return oscillator_value(state, path, held);
	}
	if (path.starts_with("lfo")) {
		return lfo_value(state, path);
	}
	if (path.starts_with("envelope")) {
		return envelope_value(state, path);
	}
	if (path.starts_with("modulator")) {
		return modulator_value(state, path, held);
	}
	if (path.starts_with("unison/")) {
		return unison_value(state, path);
	}
	if (path.starts_with("dx7/")) {
		return dx7_value(state, path, held);
	}
	return top_level_value(state, path);
}

bool write_top_level(SoundState& state, std::string_view path, const serialization::Value& value) {
	const int32_t n = int_or_zero(value);
	synth::VoicingState& v = state.plays.voicing;
	if (path == "polyphonic") {
		v.polyphony = parse_polyphony_mode(value.str());
	}
	else if (path == "voicePriority") {
		v.priority = static_cast<plugin::VoicePriority>(n);
	}
	else if (path == "mode") {
		set_engine(state, parse_synth_mode(value.str()));
	}
	else if (path == "transpose") {
		v.master.transpose = static_cast<int16_t>(n);
	}
	else if (path == "cents") {
		v.master.cents = static_cast<int8_t>(n);
	}
	else if (path == "maxVoices") {
		v.max_voices = static_cast<uint8_t>(n);
	}
	else {
		return false;
	}
	return true;
}

// One branch per oscillator key, each written to the part of the state that holds it; a type switch through the slot's
// whole source:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool write_oscillator(SoundState& state, std::string_view path, const serialization::Value& value) {
	const std::optional<size_t> s = index_after(path, 3, '2');
	if (!s) {
		return false;
	}
	const std::string_view rest = path.substr(5);
	const int32_t n = int_or_zero(value);
	constexpr std::array<std::string_view, 9> kSlotKeys{
	    "linearInterpolation", "loopMode", "reversed",   "timeStretchEnable", "timeStretchAmount", "type",
	    "transpose",           "cents",    "retrigPhase"};
	if (std::ranges::find(kSlotKeys, rest) == kSlotKeys.end() && (rest != "oscillatorSync" || *s != 1)) {
		return false;
	}
	if (rest == "type") {
		edit_slot(state, *s, [&](SlotEdit& edit) { edit.source.osc_type = parse_osc_type(value.str()); });
		return true;
	}
	if (rest == "oscillatorSync") { // on the second oscillator
		set_oscillator_sync(state, n != 0);
		return true;
	}
	if (rest == "transpose" || rest == "cents" || rest == "retrigPhase") {
		synth::Pitch& pitch = source_pitch_of(state, *s);
		if (rest == "transpose") {
			pitch.tuning.transpose = static_cast<int16_t>(n);
		}
		else if (rest == "cents") {
			pitch.tuning.cents = static_cast<int8_t>(n);
		}
		else {
			pitch.retrigger = retrigger_of_word(static_cast<uint32_t>(n)); // the phase as a file writes it, signed
		}
		return true;
	}
	synth::SamplePlayback& playback = sample_playback_of(state, *s);
	if (rest == "linearInterpolation") {
		playback.interpolation = n != 0 ? plugin::InterpolationMode::Linear : plugin::InterpolationMode::Smooth;
	}
	else if (rest == "loopMode") {
		playback.repeat_mode = static_cast<SampleRepeatMode>(n);
	}
	else if (rest == "reversed") {
		playback.reversed = n != 0;
	}
	else if (rest == "timeStretchEnable") {
		playback.pitch_and_speed_independent = n != 0;
	}
	else { // timeStretchAmount
		playback.time_stretch_amount = static_cast<int8_t>(n);
	}
	return true;
}

bool write_lfo(SoundState& state, std::string_view path, const serialization::Value& value) {
	const std::optional<size_t> l = index_after(path, 3, '4');
	if (!l) {
		return false;
	}
	synth::LfoState& lfo_state = lfo_of(state, *l);
	const std::string_view rest = path.substr(5);
	if (rest == "type") {
		lfo_state.shape = parse_lfo_type(value.str());
	}
	else if (rest == "syncLevel") {
		lfo_state.sync_level = plugin::sync_level_from_index(int_or_zero(value));
	}
	else if (rest == "syncType") {
		lfo_state.sync_type = static_cast<plugin::SyncType>(int_or_zero(value));
	}
	else {
		return false;
	}
	return true;
}

bool write_envelope(SoundState& state, std::string_view path, const serialization::Value& value) {
	const auto at = envelope_path(path);
	if (!at) {
		return false;
	}
	synth::EnvelopeState& e = envelope_of(state, at->first);
	if (at->second == "mode") {
		e.mode = synth::envelope_mode_from(value.str());
	}
	else if (at->second == "curve") {
		e.curve = synth::EnvelopeState::clamped_curve(int_or_zero(value));
	}
	else if (at->second == "follow") {
		e.follow = synth::envelope_follow_from(value.str());
	}
	else {
		return false;
	}
	return true;
}

bool write_modulator(SoundState& state, std::string_view path, const serialization::Value& value) {
	const std::optional<size_t> m = index_after(path, 9, '2');
	if (!m) {
		return false;
	}
	synth::Pitch& pitch = modulators_of(state)[*m];
	const std::string_view rest = path.substr(11);
	const int32_t n = int_or_zero(value);
	if (rest == "transpose") {
		pitch.tuning.transpose = static_cast<int16_t>(n);
	}
	else if (rest == "cents") {
		pitch.tuning.cents = static_cast<int8_t>(n);
	}
	else if (rest == "retrigPhase") {
		pitch.retrigger = retrigger_of_word(static_cast<uint32_t>(n));
	}
	else if (rest == "toModulator1" && *m == 1) {
		modulator_routing_of(state) = n != 0;
	}
	else {
		return false;
	}
	return true;
}

bool write_dx7(SoundState& state, std::string_view path, const serialization::Value& value) {
	synth::Pitch& pitch = dx7_pitch_of(state);
	const std::string_view rest = path.substr(4);
	const int32_t n = int_or_zero(value);
	if (rest == "transpose") {
		pitch.tuning.transpose = static_cast<int16_t>(n);
	}
	else if (rest == "cents") {
		pitch.tuning.cents = static_cast<int8_t>(n);
	}
	else if (rest == "retrigPhase") {
		pitch.retrigger = retrigger_of_word(static_cast<uint32_t>(n)); // the phase as a file writes it, signed
	}
	else {
		return false;
	}
	return true;
}

bool write_unison(SoundState& state, std::string_view path, const serialization::Value& value) {
	synth::UnisonState& u = state.plays.voicing.unison;
	const std::string_view rest = path.substr(7);
	const int32_t n = int_or_zero(value);
	if (rest == "num") {
		u.count = static_cast<uint8_t>(n);
	}
	else if (rest == "detune") {
		u.detune = static_cast<int8_t>(n);
	}
	else if (rest == "spread") {
		u.spread = static_cast<uint8_t>(n);
	}
	else {
		return false;
	}
	return true;
}

} // namespace

std::optional<serialization::Value> setting_value(const SoundState& state, std::string_view path) {
	return any_value(state, path);
}

std::optional<int32_t> held_setting(const SoundState& state, std::string_view path) {
	const SettingInfo* row = plugin::find_setting(kSettings, path);
	const Answer value = any_value(state, path, true);
	if (!value) {
		return std::nullopt;
	}
	if (row->kind == Choice) {
		return plugin::stored_value(*row, value->str());
	}
	const std::optional<int64_t> n = plugin::whole_number(value->str());
	return n ? std::optional<int32_t>{static_cast<int32_t>(*n)} : std::nullopt;
}

bool allows_setting(const SoundState& state, std::string_view path, const serialization::Value& value) {
	const auto ringable = [](OscType type) { return type <= OscType::Wavetable; };
	if (path == "mode" && parse_synth_mode(value.str()) == SynthMode::Ringmod) {
		return ringable(source_type(state, SourceId::A)) && ringable(source_type(state, SourceId::B));
	}
	if (synth_mode(state) == SynthMode::Ringmod && path.starts_with("osc") && path.ends_with("/type")) {
		return ringable(parse_osc_type(value.str()));
	}
	return true;
}

bool takes_setting(const SoundState& state, std::string_view path) {
	return any_value(state, path).has_value();
}

std::vector<std::string_view> write_setting(SoundState& state, std::string_view path,
                                            const serialization::Value& value) {
	const SettingInfo* row = plugin::find_setting(kSettings, path);
	if (row == nullptr || row->kind == Structured) {
		return {};
	}
	const SoundState before = state;
	if (plugin::find_setting(effects::kEffectSettings, path) != nullptr) {
		(void)effects::write_effect_setting(state.plays.fx, path, value);
	}
	else if (path.starts_with("osc")) {
		(void)write_oscillator(state, path, value);
	}
	else if (path.starts_with("lfo")) {
		(void)write_lfo(state, path, value);
	}
	else if (path.starts_with("envelope")) {
		(void)write_envelope(state, path, value);
	}
	else if (path.starts_with("modulator")) {
		(void)write_modulator(state, path, value);
	}
	else if (path.starts_with("unison/")) {
		(void)write_unison(state, path, value);
	}
	else if (path.starts_with("dx7/")) {
		(void)write_dx7(state, path, value);
	}
	else {
		(void)write_top_level(state, path, value);
	}
	return changed_entries(before, state);
}

} // namespace deluge::instruments::classic
