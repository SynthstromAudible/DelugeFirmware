/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/clip/clip_view.h"
#include "util/containers.h"
#include "util/exceptions.h"
#include "util/render_model_writes.h"
import std.compat;

class Clip;

/// The ordered list of Clips in a Song section. Legacy method names are kept from the old
/// ResizeablePointerArray-based implementation; modernise call sites incrementally.
class ClipArray final {
public:
	ClipArray() = default;

	Clip** getElementAddress(int32_t index) { return &clips_[index]; }

	std::expected<void, Error> insertClipAt(Clip* clip, int32_t index) {
		// Refused, not clamped: an index outside the list is a caller's bug, and inserting there writes out of bounds
		if (index < 0 || index > std::ssize(clips_)) {
			return std::unexpected(Error::UNSPECIFIED);
		}
		AudioExcludedSection section; // the render walks this container: see noteEdit()
		noteEdit();
		deluge::model::give_view(*clip); // the render may reach it from now on: it reads it as its records stand
		try {
			clips_.insert(clips_.begin() + index, clip);
		} catch (deluge::exception&) {
			return std::unexpected(Error::INSUFFICIENT_RAM);
		}
		return {};
	}

	std::expected<void, Error> reserveExtra(int32_t numAdditionalElementsNeeded) {
		AudioExcludedSection section; // the render walks this container: see noteEdit()
		note_storage_edit();
		try {
			clips_.reserve(clips_.size() + numAdditionalElementsNeeded);
		} catch (deluge::exception&) {
			return std::unexpected(Error::INSUFFICIENT_RAM);
		}
		return {};
	}

	auto erase(deluge::fast_vector<Clip*>::iterator first, deluge::fast_vector<Clip*>::iterator last) {
		AudioExcludedSection section; // the render walks this container: see noteEdit()
		noteEdit();
		return clips_.erase(first, last);
	}
	auto erase(deluge::fast_vector<Clip*>::iterator at) {
		AudioExcludedSection section; // the render walks this container: see noteEdit()
		noteEdit();
		return clips_.erase(at);
	}

	int32_t getIndexForClip(const Clip* clip) const {
		auto it = std::ranges::find(clips_, clip);
		return (it != clips_.end()) ? static_cast<int32_t>(it - clips_.begin()) : -1;
	}

	// Standard container surface. Each access the render makes counts once (deluge::RenderReads::clip_lists)
	[[nodiscard]] size_t size() const {
		deluge::note_clip_list_read();
		return clips_.size();
	}
	[[nodiscard]] bool empty() const {
		deluge::note_clip_list_read();
		return clips_.empty();
	}
	/// @brief Swap two clips in place (a session-view clip drag).
	/// @param a Index of the first clip.
	/// @param b Index of the second clip.
	void swapClips(int32_t a, int32_t b) {
		if (a == b) {
			return; // no change
		}
		AudioExcludedSection section; // the render walks this container: see noteEdit()
		noteEdit();
		std::swap(clips_[a], clips_[b]);
	}

	void clear() {
		AudioExcludedSection section; // the render walks this container: see noteEdit()
		noteEdit();
		clips_.clear();
	}
	Clip*& operator[](size_t i) {
		deluge::note_clip_list_read();
		return clips_[i];
	}
	Clip* const& operator[](size_t i) const {
		deluge::note_clip_list_read();
		return clips_[i];
	}
	auto begin() {
		deluge::note_clip_list_read();
		return clips_.begin();
	}
	auto end() { return clips_.end(); }
	auto begin() const {
		deluge::note_clip_list_read();
		return clips_.begin();
	}
	auto end() const { return clips_.end(); }

private:
	/// Every structural edit runs inside an AudioExcludedSection (libdeluge/system.h): the render walks a song's clips
	/// and, on the device, preempts thread mode at any instruction. Each edit also reports to the probe
	/// (util/structural_edit_probe.h), which counts any made outside a section. An edit of the current song's lists
	/// marks the MIDI mapping index stale: it offers a session clip's mute command at the clip's place in the session.
	/// Another song's (one a load is building) is indexed once it is made current, which marks the index itself.
	void noteEdit() const;
	/// A change of storage alone (a reserve): reported to the probe, since the clips may move, but the list's order
	/// and contents stay, so neither the mapping index nor the topology is marked.
	void note_storage_edit() const;

	deluge::fast_vector<Clip*> clips_{};
};
