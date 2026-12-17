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

#include "model/project_bridge/main_values.h"

#include "effects/words.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/words.h"
#include "project/main_keys.h"
#include "serialization/schema/extras.h"
#include "serialization/value.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::bridge {

namespace {

using serialization::Value;
using serialization::schema::Extras;

constexpr std::array<std::string_view, 2> kOscillators{"osc1", "osc2"};
constexpr std::string_view kLoopMode = "loopMode";

/// The word next writes for the setting @p text reads as under @p key: the fallback main's value is read as.
std::string_view fallback_of(std::string_view key, std::string_view text) {
	if (key == "mode") {
		return instruments::classic::to_string(instruments::classic::parse_synth_mode(text));
	}
	if (key == "lpfMode") {
		return effects::to_string(effects::parse_lpf_mode(text));
	}
	return effects::to_string(effects::parse_mod_fx_type(text)); // modFXType
}

/// Keep @p element's value of @p key when it is the value main added (project::is_main_value).
void keep_word(project::MainKeyHome home, std::string_view key, const Value& element, Extras& into) {
	const Value* held = element.is_map() ? element.find(key) : nullptr;
	if (held == nullptr || !held->is_scalar() || !project::is_main_value(home, key, held->str())) {
		return;
	}
	project::keep_main_value(key, element, fallback_of(key, held->str()), into);
}

/// The kept name of oscillator @p osc's repeat mode.
std::string loop_mode_key(std::string_view osc) {
	return std::string{osc} + "." + std::string{kLoopMode};
}

/// Replace @p map's @p key with the text to write for it (keeping its scalar kind), forgetting the kept value under
/// @p kept_key once next no longer writes the fallback.
void write_value(Extras& kept, std::string_view kept_key, Value& map, std::string_view key) {
	const Value* written = map.is_map() ? map.find(key) : nullptr;
	if (written == nullptr || !written->is_scalar()) {
		return;
	}
	const std::string text = project::write_main_value(kept, kept_key, written->str());
	if (text != written->str()) {
		map.replace_or_append(std::string{key},
		                      written->is_number() ? Value::make_number_text(text) : Value::make_text(text));
	}
}

} // namespace

void keepSoundMainValues(const Value& sound, Extras& into) {
	if (!sound.is_map()) {
		return;
	}
	keep_word(project::MainKeyHome::Sound, "mode", sound, into);
	keep_word(project::MainKeyHome::Sound, "lpfMode", sound, into);
	keep_word(project::MainKeyHome::Effects, "modFXType", sound, into);
	constexpr auto kStretch = std::to_underlying(instruments::classic::SampleRepeatMode::Stretch);
	for (const std::string_view osc : kOscillators) {
		const Value* element = sound.find(osc);
		const Value* mode = element != nullptr && element->is_map() ? element->find(kLoopMode) : nullptr;
		if (mode == nullptr || !mode->is_scalar()) {
			continue;
		}
		if (!project::is_main_value(project::MainKeyHome::Oscillator, kLoopMode, mode->str())) {
			continue;
		}
		auto kept = Value::make_map();
		kept.set("main", *mode);
		kept.set("as", Value::make_text(std::to_string(kStretch)));
		into.keep(loop_mode_key(osc), std::move(kept));
	}
}

void writeSoundMainValues(Extras& kept, instruments::classic::SoundPieces& pieces) {
	if (kept.empty()) {
		return;
	}
	write_value(kept, "mode", pieces.head, "mode");
	write_value(kept, "lpfMode", pieces.effect_attributes, "lpfMode");
	write_value(kept, "modFXType", pieces.effect_attributes, "modFXType");
	for (const std::string_view osc : kOscillators) {
		if (Value* element = pieces.body.is_map() ? pieces.body.find_mut(osc) : nullptr) {
			write_value(kept, loop_mode_key(osc), *element, kLoopMode);
		}
	}
}

void keepChainMainValues(const Value& element, Extras& into) {
	keep_word(project::MainKeyHome::Effects, "modFXType", element, into);
}

void writeChainMainValues(Extras& kept, Value& attributes) {
	write_value(kept, "modFXType", attributes, "modFXType");
}

void forgetMainValue(Extras& kept, std::string_view path) {
	if (kept.empty()) {
		return;
	}
	if (path == "mode" || path == "lpfMode" || path == "modFXType") {
		kept.erase(path);
		return;
	}
	for (const std::string_view osc : kOscillators) {
		if (path.size() == osc.size() + 1 + kLoopMode.size() && path.starts_with(osc) && path[osc.size()] == '/'
		    && path.ends_with(kLoopMode)) {
			kept.erase(loop_mode_key(osc));
		}
	}
}

} // namespace deluge::bridge
