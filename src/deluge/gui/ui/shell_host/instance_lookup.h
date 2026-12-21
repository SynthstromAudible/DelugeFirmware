#pragma once

/// @file
/// @brief The arrangement's tracks, clips and instances named by their model ids, the lookups the arrangement's host
///        and the arranger's root share.

#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_snapshot.h"
#include "project/topology/ids.h"
import std.compat;
import deluge.base.contract;
using namespace deluge::site::literals;

namespace deluge::gui::shell_host {

/// @return The track @p output plays. Every output on the current song's list has its id: `Song::addOutput`,
///         `Song::replaceInstrument` and `Song::replaceOutputLowLevel` give an output its id as it joins the list
///         (`Song::adoptOutput`, or a minted id), and a song being read gets its ids (`Song::assignMissingIds`, in
///         `Song::readFromFile`) before it is current.
[[nodiscard]] inline project::TrackId track_of(const ::Output& output) {
	deluge::contract::audit(output.id().has_value(), "an output on the song's list has its id"_f);
	return project::TrackId{output.id().value_or(0)};
}

/// @return @p clip's id, or nullopt for none.
[[nodiscard]] inline std::optional<project::ClipId> clip_id_of(const ::Clip* clip) {
	return clip != nullptr ? std::optional{project::ClipId{clip->id()}} : std::nullopt;
}

/// @return The instance at @p index of @p output's instances in the current song, or nullopt when out of range.
[[nodiscard]] inline std::optional<model::InstanceView> instance_at(const ::Output& output, int32_t index) {
	const model::InstanceList instances = model::instances_of(*currentSong, output);
	return index >= 0 && index < instances.size() ? std::optional{instances[index]} : std::nullopt;
}

} // namespace deluge::gui::shell_host
