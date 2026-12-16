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
#include "project/lane_write_scope.h"

#include "base/panic.h"
#include "definitions.h"
#include "host/chains/naming.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "instruments/classic/params.h"
#include "instruments/classic/route_key.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baseline_names.h"
#include "project/param_encode.h"
#include "serialization/tree.h"
#include "serialization/value.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"

#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>

namespace deluge::bridge {

namespace {

using serialization::Value;
namespace classic = deluge::instruments::classic;

using project::BaselineHolder;
using project::kCcValuesTag;
using project::kRouteAmountsTag;
using project::kRoutePolaritiesTag;

/// @brief The table naming the params of a @p holder element.
std::span<const plugin::ParamInfo> tableOf(BaselineHolder holder) {
	if (holder == BaselineHolder::Sound) {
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

/// @brief Read one baseline tag's map into @p into, recording in @p named what it names.
void readTag(std::string_view tag, const Value& map, BaselineHolder holder, project::DocBaselines& into,
             project::NamedBaselines& named) {
	named.routes = named.routes || tag == kRouteAmountsTag;
	named.ccs = named.ccs || tag == kCcValuesTag;
	for (const auto& [name, value] : map.entries()) {
		if (tag == kRoutePolaritiesTag) {
			if (const std::optional<plugin::ParamId> route = classic::route_of_key(name)) {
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
		if (tag == kRouteAmountsTag) {
			if (const std::optional<plugin::ParamId> route = classic::route_of_key(name)) {
				into.routes[*route].amount = *number;
			}
		}
		else if (tag == kCcValuesTag) {
			if (const std::optional<uint8_t> cc = project::cc_of_key(name)) {
				into.ccs[*cc] = *number;
			}
		}
		else if (const plugin::ParamInfo* info = plugin::find_param(tableOf(holder), name)) {
			into.params[info->id] = *number;
		}
	}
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
	const plugin::ParamNaming* naming = holder == BaselineHolder::Sound  ? &classic::kNaming
	                                    : holder == BaselineHolder::Midi ? nullptr
	                                                                     : &host::chains::kNaming;
	const project::EncodedBaselines tags = project::encode_baselines(*table, holder, naming, &classic::route_key);
	if (tags.unnamed) {
		skippedBaseline();
	}
	if (!tags.members.entries().empty()) {
		out.writeValue(tags.members);
	}
}

bool readBaselineTag(Deserializer& in, char const* tagName, const void* key, BaselineHolder holder) {
	if (!project::is_baseline_tag(tagName, holder)) {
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
