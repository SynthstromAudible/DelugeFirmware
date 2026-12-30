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
module;

#include "project/captured_versions.h"
#include "project/containers.h"
#include "project/topology/ids.h"

/// @file
/// @brief What a step's versions keep alive through their stores: the drums and the outputs they name.
export module deluge.project.step_retain;

import std.compat;
import deluge.project.retains;

export namespace deluge::project {

/// @brief The retains of one step's versions on its song's drum and track stores, held while it lives.
///        - Drums: each kit row of a track version whose kit the step changed (a track whose device the step left as
///          it was gives back the rows it holds: no row comes back by it), and each drum whose record a pair holds.
///        - Outputs: the track of each pair that makes or erases a track.
///        Move-only; destroying it, or assigning another over it, releases what it retained.
class StepRetain {
public:
	StepRetain() = default;
	/// @brief Retains what @p pairs' versions name in @p retains. All or none: no room throws, retaining none.
	StepRetain(StoreRetains& retains, const CapturedVersions& pairs);
	~StepRetain() { release(); }
	StepRetain(const StepRetain&) = delete;
	StepRetain& operator=(const StepRetain&) = delete;
	StepRetain(StepRetain&& other) noexcept
	    : retains_{std::exchange(other.retains_, nullptr)}, drums_{std::move(other.drums_)},
	      tracks_{std::move(other.tracks_)} {}
	/// @brief Releases its own retains and takes @p other's: a key both retain stays retained, @p other's retain on it
	///        having been taken when @p other was made.
	StepRetain& operator=(StepRetain&& other) noexcept {
		if (this != &other) {
			release();
			retains_ = std::exchange(other.retains_, nullptr);
			drums_ = std::move(other.drums_);
			tracks_ = std::move(other.tracks_);
		}
		return *this;
	}

	/// @return The drums it retains.
	[[nodiscard]] std::span<const KitRowId> drums() const noexcept { return drums_; }
	/// @return The tracks whose outputs it retains.
	[[nodiscard]] std::span<const TrackId> tracks() const noexcept { return tracks_; }

private:
	void release() noexcept;

	StoreRetains* retains_{nullptr};
	model_vector<KitRowId> drums_;
	model_vector<TrackId> tracks_;
};

} // namespace deluge::project
