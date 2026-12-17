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
#include "host/chains/naming.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/naming.h"
#include "instruments/classic/route_key.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baseline_names.h"
#include "project/param_address.h"
#include "project/param_codec.h"
#include "project/param_encode.h"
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
namespace classic = deluge::instruments::classic;

using project::BaselineHolder;
/// @brief A baseline that changes its param has no name to save it under: the song would reload it as 0 and shift
/// every clip of its owner by it. Every param and route a baseline is taken for has one, so this is a bug.
void skippedBaseline() {
	if constexpr (ALPHA_OR_BETA_VERSION) {
		FREEZE_WITH_ERROR("E484");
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
		if (map != nullptr && map->is_map()) {
			const project::BaselineTagNames names{.naming = holder == BaselineHolder::Sound ? &classic::kNaming
			                                                                                : &host::chains::kNaming,
			                                      .route_of_key = &classic::route_of_key};
			project::read_baseline_tag(tagName, *map, names, read->by_holder[key], read->named_by_holder[key]);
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
