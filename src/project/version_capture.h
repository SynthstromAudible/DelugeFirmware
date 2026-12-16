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
#pragma once
/// @file
/// @brief The capture frame: while it is open, each owner record a recorded write replaces (an output's, an owner's
/// baselines, a track) is noted with the version it held, so an undo step can hold the pair (before, after) and put
/// back what the step changed (parts.h, restore3).

#include "project/baselines.h"
#include "project/containers.h"
#include "project/doc_output.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <cstdint>

namespace deluge::project {

class Song;

/// @brief One record's version before a step and after it. An empty before: the step made it; an empty after: the
/// step erased it.
template <class Key, class T>
struct VersionPair {
	Key key;
	Shared<T> before;
	Shared<T> after;
};

/// @brief The records a step replaced, each as its pair of versions.
struct CapturedVersions {
	model_vector<VersionPair<uint32_t, DocOutput>> outputs;
	model_vector<VersionPair<OwnerId, DocBaselines>> baselines;
	model_vector<VersionPair<TrackId, Track>> tracks;

	/// @return Whether the step replaced no record.
	[[nodiscard]] bool empty() const { return outputs.empty() && baselines.empty() && tracks.empty(); }
};

/// @brief While open, notes the version each of @c model's output, baselines and track records held before its first
/// write, restore or erase under a recorded write (LaneWrite::Edit or LaneWrite::RecordingCommit). Frames nest; the
/// innermost one notes. A copy of the model (a trial) is not noted.
class VersionCapture {
public:
	/// @brief Whether the frame keeps what it notes, or only shields an outer frame from the writes made in it.
	enum class Keeps : uint8_t { Versions, Nothing };

	explicit VersionCapture(Song& model, Keeps keeps = Keeps::Versions);
	~VersionCapture();
	VersionCapture(const VersionCapture&) = delete;
	VersionCapture& operator=(const VersionCapture&) = delete;
	VersionCapture(VersionCapture&&) = delete;
	VersionCapture& operator=(VersionCapture&&) = delete;

	/// @return Each record noted since the frame opened (or since the last take), with its version as it stands now;
	///         a record that holds the version it held before is left out. The frame then notes afresh.
	[[nodiscard]] CapturedVersions take();

private:
	static void note_output(const uint32_t& key, const Shared<DocOutput>& before, void* frame);
	static void note_baselines(const OwnerId& key, const Shared<DocBaselines>& before, void* frame);
	static void note_track(TrackId key, const Shared<Track>& before, void* frame);

	Song& model_;
	CapturedVersions noted_;
	RecordStore<uint32_t, DocOutput>::Noted outer_outputs_;
	RecordStore<OwnerId, DocBaselines>::Noted outer_baselines_;
	Topology::TrackNoted outer_tracks_;
};

} // namespace deluge::project
