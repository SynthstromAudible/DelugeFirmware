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

/// @file
/// @brief The topology publish case and the model retire case: what publishing the song's topology at an operation's
/// end costs (the snapshot's build and free), and what holding model payloads until the render has begun two blocks
/// since costs (the queue's work, not the payloads' frees).

#include "bench/cases.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/topology_snapshot.h"
#include "modulation/params/param_manager.h"
#include "project/model_memory.h"
#include "storage/storage_manager.h"
#include "util/model_retire_queue.h"

import std.compat;
import deluge.base.concurrency.snapshot_domain;

namespace deluge::bench {
namespace {

/// The outputs the published song holds.
constexpr std::size_t kTopologyOutputs = 16;
/// The payloads one block lets go of and reclaims.
constexpr std::size_t kRetiredPayloads = 1000;

/// @return How many outputs @p song lists.
std::size_t outputs_of(const Song& song) {
	std::size_t count = 0;
	for (const Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		++count;
	}
	return count;
}

/// The case's song: a blank song, as the boot sets one up, with kTopologyOutputs MIDI outputs and its records read
/// from them. The DSP bench runs before the app, so there is no current song to publish.
Song* publish_song() {
	static Song* song = []() -> Song* {
		void* memory = deluge::memory::alloc_fast(sizeof(Song), alignof(Song));
		if (memory == nullptr) {
			return nullptr;
		}
		auto* made = new (memory) Song();
		made->paramManager.setupUnpatched();
		deluge::model::initGlobalParams(&made->paramManager);
		made->setupDefault();
		while (outputs_of(*made) < kTopologyOutputs) {
			ParamManagerForTimeline params;
			params.setupMIDI();
			Output* output = StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params);
			if (output == nullptr) {
				return nullptr;
			}
			output->next = made->live.media.first_output;
			made->live.media.first_output = output;
		}
		deluge::bridge::seed_tracks_from_list(*made); // the list built here, its records' tracks
		return made;
	}();
	return song;
}

/// A payload the retire queue holds: its link and the count its destroy adds to.
struct Payload {
	project::RetireLink link;
	std::size_t* destroyed;
};

/// The model retire case's queue, over a render domain of its own whose epochs the case advances.
struct RetireRig {
	base::concurrency::SnapshotDomain domain;
	util::ModelRetireQueue queue{domain};
	std::array<Payload, kRetiredPayloads> payloads{};
};

RetireRig& retire_rig() {
	static RetireRig* rig = new RetireRig{};
	return *rig;
}

} // namespace

void TopologyPublishCase::setup(std::size_t /*n*/) {
	(void)publish_song();
}

void TopologyPublishCase::block(std::size_t /*n*/) {
	Song* song = publish_song();
	if (song == nullptr) {
		return;
	}
	const std::optional<model::TopologySnapshot> built = model::build_topology_snapshot(song->project.topology, *song);
	built_ += (built && built->complete) ? 1 : 0;
}

void ModelRetireCase::setup(std::size_t /*n*/) {
	RetireRig& rig = retire_rig();
	rig.domain.advance_epoch(); // the render has run: a retired payload waits
	for (Payload& payload : rig.payloads) {
		payload.destroyed = &destroyed_;
		payload.link.destroy = [](project::RetireLink* link) noexcept {
			++*reinterpret_cast<Payload*>(link)->destroyed;
		};
	}
}

void ModelRetireCase::block(std::size_t /*n*/) {
	RetireRig& rig = retire_rig();
	for (Payload& payload : rig.payloads) {
		rig.queue.retire(&payload.link);
	}
	rig.domain.advance_epoch();
	rig.domain.advance_epoch();
	rig.queue.reclaim();
}

} // namespace deluge::bench
