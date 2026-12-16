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

#include "model/project_bridge/baseline_codec.h"
#include "definitions_cxx.hpp"
#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/lane_write_scope.h"

#include "base/panic.h"
#include "definitions.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/params.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/param_address.h"
#include "serialization/tree.h"
#include "serialization/value.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "synth/modulation/cable.h"
#include "util/functions.h" // sourceToString, stringToSource
#include "util/misc.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace deluge::bridge {

namespace {

using serialization::Value;
namespace params = deluge::modulation::params;
namespace classic = deluge::instruments::classic;

constexpr std::string_view kPatchedTag = "presetPatchedParams";
constexpr std::string_view kUnpatchedTag = "presetUnpatchedParams";
constexpr std::string_view kCablesTag = "presetPatchCables";
constexpr std::string_view kPolaritiesTag = "presetPatchCablePolarities";
constexpr std::string_view kMidiTag = "presetMidiValues";

/// @brief The table naming the params of a @p holder element.
std::span<const plugin::ParamInfo> tableOf(BaselineHolder holder) {
	if (holder == BaselineHolder::SOUND) {
		return classic::kParams;
	}
	return host::chains::kParams;
}

/// @brief A baseline that changes its param has no name to save it under: the song would reload it as 0 and shift
/// every clip of its owner by it. Every param and route a baseline is taken for has one, so this is a bug.
void skippedBaseline() {
	if constexpr (ALPHA_OR_BETA_VERSION) {
		FREEZE_WITH_ERROR("E484");
	}
}

/// @brief A route's key, as #5425's patchRouteKey: its destination's file name, then its sources from the
/// destination outward, joined by dots; empty for a route that names none. A cable to no param ("none") keeps its
/// amount, so it is named too: routeOf() reads it back.
std::string routeKey(plugin::ParamId depth) {
	const synth::CableTarget route{cableWordOf(depth)};
	std::string key = params::paramNameForFile(params::Kind::UnpatchedSound, route.param_index());
	if (key.empty() || route.is_param()) {
		return {};
	}
	key += '.';
	key += sourceToString(route.top_source());
	if (route.has_second_source()) {
		key += '.';
		key += sourceToString(route.second_source_from_top());
	}
	return key;
}

/// @brief The route @p key names (routeKey's inverse), or nullopt.
std::optional<plugin::ParamId> routeOf(std::string_view key) {
	std::string parts[3];
	std::size_t count = 0;
	for (std::size_t start = 0; count < 3;) {
		const std::size_t dot = key.find('.', start);
		parts[count++] =
		    std::string{key.substr(start, dot == std::string_view::npos ? key.size() - start : dot - start)};
		if (dot == std::string_view::npos) {
			break;
		}
		start = dot + 1;
	}
	// A destination and one or two sources: a key with more parts names no route
	if (count < 2 || std::ranges::count(key, '.') > 2) {
		return std::nullopt;
	}
	// "none" names several slots: a cable to no param is the cable reader's, the unknown destination. A name no param
	// has (GLOBAL_NONE, or the pre-3.2 "range") names no route.
	const params::ParamType param =
	    parts[0] == "none" ? static_cast<params::ParamType>(classic::flat_index(classic::kUnknownDestination))
	                       : params::fileStringToParam(params::Kind::UnpatchedSound, parts[0].c_str(), true);
	if (param >= params::UNPATCHED_START
	    || (parts[0] != "none"
	        && (param == util::to_underlying(params::GLOBAL_NONE)
	            || param == util::to_underlying(params::PLACEHOLDER_RANGE)))) {
		return std::nullopt; // a cable goes to a patched param
	}
	synth::CableTarget route = synth::CableTarget::param(static_cast<uint8_t>(param));
	for (std::size_t i = 1; i < count; i++) {
		const PatchSource source = stringToSource(parts[i].c_str());
		if (source == PatchSource::None) {
			return std::nullopt;
		}
		route = route.add_source(source);
	}
	return cableDepthIdOf(route.word);
}

/// @brief A scalar's whole decimal int32, or nullopt.
std::optional<int32_t> intOf(const Value& value) {
	const std::string* text = serialization::text_of(&value);
	if (text == nullptr) {
		return std::nullopt;
	}
	int32_t number = 0;
	const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), number, 10);
	if (error != std::errc{} || end != text->data() + text->size()) {
		return std::nullopt;
	}
	return number;
}

/// @brief Write @p members as the member @p tag, unless it is empty.
void writeMember(Serializer& out, std::string_view tag, Value members) {
	if (members.entries().empty()) {
		return;
	}
	Value member = Value::makeMap();
	member.set(std::string{tag}, std::move(members));
	out.writeValue(member);
}

void writeSoundBaselines(Serializer& out, const project::DocBaselines& baselines) {
	Value patched = Value::makeMap();
	Value unpatched = Value::makeMap();
	for (const auto& [id, value] : baselines.params) {
		const plugin::ParamInfo* info = plugin::find_param(classic::kParams, id);
		if (value == 0) {
			continue;
		}
		if (info == nullptr) {
			skippedBaseline();
			continue;
		}
		Value& tag = runtimeIndexOf(params::Kind::Patched, id).has_value() ? patched : unpatched;
		tag.set(std::string{info->file_name}, Value::makeNumber(value));
	}
	Value cables = Value::makeMap();
	Value polarities = Value::makeMap();
	for (const auto& [depth, route] : baselines.routes) {
		const std::string key = routeKey(depth);
		if (key.empty()) {
			if (route.amount != 0 || static_cast<classic::Polarity>(route.polarity) != classic::Polarity::Bipolar) {
				skippedBaseline();
			}
			continue;
		}
		if (route.amount != 0) {
			cables.set(key, Value::makeNumber(route.amount));
		}
		const auto polarity = static_cast<classic::Polarity>(route.polarity);
		if (polarity != classic::Polarity::Bipolar) {
			polarities.set(key, Value::makeScalar(std::string{classic::to_string(polarity)}));
		}
	}
	writeMember(out, kPatchedTag, std::move(patched));
	writeMember(out, kUnpatchedTag, std::move(unpatched));
	writeMember(out, kCablesTag, std::move(cables));
	writeMember(out, kPolaritiesTag, std::move(polarities));
}

void writeGlobalBaselines(Serializer& out, const project::DocBaselines& baselines) {
	Value unpatched = Value::makeMap();
	for (const auto& [id, value] : baselines.params) {
		const plugin::ParamInfo* info = plugin::find_param(host::chains::kParams, id);
		if (value == 0) {
			continue;
		}
		if (info == nullptr) {
			skippedBaseline();
			continue;
		}
		unpatched.set(std::string{info->file_name}, Value::makeNumber(value));
	}
	writeMember(out, kUnpatchedTag, std::move(unpatched));
}

void writeMidiBaselines(Serializer& out, const project::DocBaselines& baselines) {
	Value ccs = Value::makeMap();
	for (const auto& [cc, value] : baselines.ccs) {
		if (value != 0) {
			ccs.set("p" + std::to_string(cc), Value::makeNumber(value));
		}
	}
	writeMember(out, kMidiTag, std::move(ccs));
}

/// @brief Read one baseline tag's map into @p into, recording in @p named what it names.
void readTag(std::string_view tag, const Value& map, BaselineHolder holder, project::DocBaselines& into,
             project::NamedBaselines& named) {
	named.routes = named.routes || tag == kCablesTag;
	named.ccs = named.ccs || tag == kMidiTag;
	for (const auto& [name, value] : map.entries()) {
		if (tag == kPolaritiesTag) {
			if (const std::optional<plugin::ParamId> route = routeOf(name)) {
				const std::string* text = serialization::text_of(&value);
				into.routes[*route].polarity =
				    static_cast<uint8_t>(classic::parse_polarity(text != nullptr ? *text : std::string_view{}));
				named.polarities.push_back(*route);
			}
			continue;
		}
		const std::optional<int32_t> number = intOf(value);
		if (!number) {
			continue;
		}
		if (tag == kCablesTag) {
			if (const std::optional<plugin::ParamId> route = routeOf(name)) {
				into.routes[*route].amount = *number;
			}
		}
		else if (tag == kMidiTag) {
			uint32_t cc = 0;
			const auto [end, error] = std::from_chars(name.data() + 1, name.data() + name.size(), cc, 10);
			if (name.starts_with('p') && error == std::errc{} && end == name.data() + name.size() && cc < 128) {
				into.ccs[static_cast<uint8_t>(cc)] = *number;
			}
		}
		else if (const plugin::ParamInfo* info = plugin::find_param(tableOf(holder), name)) {
			into.params[info->id] = *number;
		}
	}
}

bool isTagOf(std::string_view tag, BaselineHolder holder) {
	switch (holder) {
	case BaselineHolder::SOUND:
		return tag == kPatchedTag || tag == kUnpatchedTag || tag == kCablesTag || tag == kPolaritiesTag;
	case BaselineHolder::GLOBAL:
		return tag == kUnpatchedTag;
	case BaselineHolder::MIDI:
		return tag == kMidiTag;
	}
	return false;
}

using NamedByOwner = project::model_map<project::OwnerId, project::NamedBaselines>;

/// @brief Move the baselines @p read holds for @p key, if any, to @p owner's, and what its tables named to @p named.
void install(::Song& song, LayeredRead& read, const void* key, std::optional<project::OwnerId> owner,
             NamedByOwner& named) {
	if (!owner) {
		return;
	}
	if (const auto tables = read.named_by_holder.find(key); tables != read.named_by_holder.end()) {
		named[*owner] = std::move(tables->second);
		read.named_by_holder.erase(tables);
	}
	const auto found = read.by_holder.find(key);
	if (found == read.by_holder.end()) {
		return;
	}
	*song.project.baselines.by_owner.write(*owner) = std::move(found->second);
	read.by_holder.erase(found);
}

void installOutput(::Song& song, LayeredRead& read, Output& output, NamedByOwner& named) {
	const std::optional<project::OwnerId> owner = baselineOwnerOf(output);
	if (output.type == OutputType::SYNTH) {
		install(song, read, static_cast<const Sound*>(static_cast<SoundInstrument*>(&output)), owner, named);
		return;
	}
	install(song, read, &output, owner, named);
	if (output.type != OutputType::KIT) {
		return;
	}
	for (Drum* drum : static_cast<Kit&>(output).drums()) {
		if (drum->type == DrumType::SOUND) {
			install(song, read, static_cast<const Sound*>(static_cast<SoundDrum*>(drum)), baselineOwnerOf(*drum),
			        named);
		}
	}
}

} // namespace

std::optional<project::OwnerId> baselineOwnerOf(const Output& output) {
	return output.id() ? std::optional{project::OwnerId::instrument(*output.id())} : std::nullopt;
}

std::optional<project::OwnerId> baselineOwnerOf(const Drum& drum) {
	return drum.id() ? std::optional{project::OwnerId::drum(*drum.id())} : std::nullopt;
}

void writeBaselines(Serializer& out, const ::Song& song, std::optional<project::OwnerId> owner, BaselineHolder holder) {
	if (!out.writesLayers() || !owner) {
		return;
	}
	const project::DocBaselines* table = song.project.baselines.of(*owner);
	if (table == nullptr) {
		return;
	}
	switch (holder) {
	case BaselineHolder::SOUND:
		writeSoundBaselines(out, *table);
		break;
	case BaselineHolder::GLOBAL:
		writeGlobalBaselines(out, *table);
		break;
	case BaselineHolder::MIDI:
		writeMidiBaselines(out, *table);
		break;
	}
}

bool readBaselineTag(Deserializer& in, char const* tagName, const void* key, BaselineHolder holder) {
	if (!isTagOf(tagName, holder)) {
		return false;
	}
	if (LayeredRead* read = in.layeredRead(); read != nullptr) {
		const Value* map = storage::treeReaderOf(in).currentValue();
		if (map != nullptr && map->isMap()) {
			readTag(tagName, *map, holder, read->by_holder[key], read->named_by_holder[key]);
		}
	}
	in.exitTag(tagName);
	return true;
}

project::model_map<project::OwnerId, project::NamedBaselines> installBaselines(::Song& song, LayeredRead& read) {
	const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Load}; // a read
	NamedByOwner named;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		installOutput(song, read, *output, named);
	}
	for (Output* output = song.live.media.first_hibernating_instrument; output != nullptr; output = output->next) {
		installOutput(song, read, *output, named);
	}
	return named;
}

} // namespace deluge::bridge
