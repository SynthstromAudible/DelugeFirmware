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
#include "project/version_capture.h"

#include "project/baselines.h"
#include "project/containers.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace deluge::project {

namespace {

/// @return Whether the write under way is one a step records.
[[nodiscard]] bool recorded_write() {
	const std::optional<LaneWrite> kind = current_lane_write();
	return kind == LaneWrite::Edit || kind == LaneWrite::RecordingCommit;
}

/// @brief Notes @p key's @p before in @p pairs, unless it is already noted or the write is not recorded.
template <class Key, class T>
void note_in(model_vector<VersionPair<Key, T>>& pairs, const Key& key, const Shared<T>& before) {
	if (!recorded_write() || std::ranges::any_of(pairs, [&](const auto& pair) { return pair.key == key; })) {
		return;
	}
	pairs.push_back(VersionPair<Key, T>{.key = key, .before = before, .after = {}});
}

/// @brief Fills each pair's after with @p now's version of its key, dropping a pair whose record holds its before.
template <class Key, class T, class Now>
void settle(model_vector<VersionPair<Key, T>>& pairs, Now now) {
	for (auto& pair : pairs) {
		pair.after = now(pair.key);
	}
	std::erase_if(pairs, [](const auto& pair) { return pair.before == pair.after; });
}

/// @brief Notes nothing: a shielding frame's hook.
template <class Key, class T>
void ignore(const Key& /*key*/, const Shared<T>& /*before*/, void* /*frame*/) {
}
void ignore_track(TrackId /*key*/, const Shared<Track>& /*before*/, void* /*frame*/) {
}

} // namespace

VersionCapture::VersionCapture(Song& model, Keeps keeps)
    : model_{model},
      outer_outputs_{model.output_structure.by_id.on_noted(
          {.note = keeps == Keeps::Versions ? &note_output : &ignore<uint32_t, DocOutput>, .context = this})},
      outer_baselines_{model.baselines.by_owner.on_noted(
          {.note = keeps == Keeps::Versions ? &note_baselines : &ignore<OwnerId, DocBaselines>, .context = this})},
      outer_tracks_{model.topology.on_track_noted(
          {.note = keeps == Keeps::Versions ? &note_track : &ignore_track, .context = this})} {
}

VersionCapture::~VersionCapture() {
	(void)model_.output_structure.by_id.on_noted(outer_outputs_);
	(void)model_.baselines.by_owner.on_noted(outer_baselines_);
	(void)model_.topology.on_track_noted(outer_tracks_);
}

CapturedVersions VersionCapture::take() {
	settle(noted_.outputs, [this](uint32_t key) { return model_.output_structure.version(key); });
	settle(noted_.baselines, [this](const OwnerId& key) { return model_.baselines.by_owner.version(key); });
	settle(noted_.tracks, [this](TrackId key) { return model_.topology.track_version(key); });
	return std::exchange(noted_, CapturedVersions{});
}

void VersionCapture::note_output(const uint32_t& key, const Shared<DocOutput>& before, void* frame) {
	note_in(static_cast<VersionCapture*>(frame)->noted_.outputs, key, before);
}

void VersionCapture::note_baselines(const OwnerId& key, const Shared<DocBaselines>& before, void* frame) {
	note_in(static_cast<VersionCapture*>(frame)->noted_.baselines, key, before);
}

void VersionCapture::note_track(TrackId key, const Shared<Track>& before, void* frame) {
	note_in(static_cast<VersionCapture*>(frame)->noted_.tracks, key, before);
}

} // namespace deluge::project
