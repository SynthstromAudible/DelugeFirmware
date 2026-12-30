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

#include "processing/engines/engine_watch.h"

#include "libdeluge/system.h"
#include "plugin/types/engine_view.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/render_domain.h"

import std.compat;
import deluge.base.concurrency.observation;
import deluge.base.concurrency.publication;

namespace deluge::processing {

namespace {

deluge::base::concurrency::Publication<WatchList, AudioEngine::RenderRetire<WatchList>> g_watch;
base::concurrency::Observation<plugin::EngineView> g_observation;
plugin::EngineView g_record;        ///< This block's (audio tier).
const WatchList* g_taken = nullptr; ///< The list this block took (audio tier).
const void* g_followed = nullptr;   ///< The voice the record follows (audio tier).
uint32_t g_age = 0;                 ///< Its age at the block's start (audio tier).
uint32_t g_last_frames = 0;         ///< The block before's length (audio tier).
bool g_followed_this_block = false; ///< A sound reported a voice this block (audio tier).

} // namespace

void watch(const WatchList& w) {
	if (const WatchList* now = g_watch.current(); now != nullptr && *now == w) {
		return;
	}
	AudioEngine::reclaimRetired(); // the lists earlier watches retired, freed once the render is past them
	auto next = std::make_unique<WatchList>(w);
	g_watch.reserve_publish(next.get());
	AudioExcludedSection section; // the render reads the slot: swap it with the render held off
	g_watch.publish(decltype(g_watch)::Owned{next.release()});
}

base::concurrency::Observation<plugin::EngineView>& engine_view_observation() {
	return g_observation;
}

const WatchList* watched() {
	return g_taken != nullptr && g_taken->any ? g_taken : nullptr;
}

void begin_engine_view_block() {
	g_taken = g_watch.current();
	g_record.watch = g_taken != nullptr ? g_taken->serial : 0;
	g_record.kind = plugin::EngineKind::None;
	g_record.sounding = false;
	g_followed_this_block = false;
}

void end_engine_view_block() {
	if (!g_followed_this_block) {
		g_followed = nullptr; // nothing sounded: the next voice starts at 0
	}
	g_observation.publish(g_record);
}

plugin::EngineView& engine_view_record() {
	return g_record;
}

uint32_t follow_voice(const void* voice, uint32_t frames) {
	g_age = voice == g_followed ? g_age + g_last_frames : 0;
	g_followed = voice;
	g_last_frames = frames;
	g_followed_this_block = true;
	return g_age;
}

} // namespace deluge::processing
