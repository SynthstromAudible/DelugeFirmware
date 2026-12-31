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
// The settings part's interaction half: building, holding, staging and the incoming slot. Runs from SDRAM
// (sdram_sources.txt); the take and the render's read are settings_publication_render.cpp's.

#include "model/song/settings_publication.h"

#include "libdeluge/system.h"
#include "model/clip/clip.h"
#include "model/song/settings_publication_slot.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

namespace deluge::model {

namespace {

/// [interaction] The part the pass built, waiting for its batch.
std::unique_ptr<SettingsPart> g_held;

/// @return [interaction] @p song's part as the model holds it now.
/// @throws The allocator's exception when there is no room.
[[nodiscard]] std::unique_ptr<SettingsPart> build(::Song& song) {
	auto part = std::make_unique<SettingsPart>();
	part->settings = song.project.settings.version();
	part->input_tick_scale = song.getInputTickScale();
	const ::Clip* sync = song.getSyncScalingClip();
	part->sync_clip_id = sync != nullptr ? std::optional<uint32_t>{sync->id()} : std::nullopt;
	part->reverb_sidechain_sync_type = AudioEngine::reverbSidechainSyncType;
	part->song = &song;
	return part;
}

/// @return [interaction] Whether @p part holds @p song's settings as the model has them now: compared in place, with
///         nothing built.
[[nodiscard]] bool holds_now(const SettingsPart& part, ::Song& song) {
	const ::Clip* sync = song.getSyncScalingClip();
	const std::optional<uint32_t> sync_id = sync != nullptr ? std::optional<uint32_t>{sync->id()} : std::nullopt;
	return part.song == &song && part.settings.get() == song.project.settings.get()
	       && part.input_tick_scale == song.getInputTickScale() && part.sync_clip_id == sync_id
	       && part.reverb_sidechain_sync_type == AudioEngine::reverbSidechainSyncType;
}

} // namespace

void hold_settings(::Song& song) noexcept {
	// A part staged for this song with no batch to take it (a take that declined it) is staged again
	const SettingsPart* newest = held_settings_for(song) ? g_held.get() : settings_slot().current();
	if (newest != nullptr && holds_now(*newest, song)) {
		return; // nothing changed: a pass builds nothing
	}
	try {
		g_held = build(song);
	} catch (...) {
		// No room: the next pass builds it again
	}
}

bool held_settings_for(const ::Song& song) noexcept {
	return g_held != nullptr && g_held->song == &song;
}

bool settings_slot_free_for(const ::Song& song) noexcept {
	const SettingsPart* staged = settings_slot().staged();
	return staged == nullptr || staged->song == &song;
}

void reserve_held_settings() {
	if (g_held != nullptr) {
		settings_slot().reserve_stage();
	}
}

bool stage_held_settings() noexcept {
	if (g_held == nullptr) {
		return false;
	}
	settings_slot().stage(SettingsSlot::Owned{g_held.release()});
	return true;
}

void discard_staged_settings() {
	settings_slot().reserve_stage();
	settings_slot().discard_staged();
}

void drop_held_settings() noexcept {
	g_held.reset();
}

void drop_held_settings_not_of(const ::Song& song) noexcept {
	if (g_held != nullptr && g_held->song != &song) {
		g_held.reset();
	}
}

void publish_incoming_settings(::Song& song) {
	std::unique_ptr<SettingsPart> part = build(song);
	settings_slot().reserve_stage();
	settings_slot().stage(SettingsSlot::Owned{part.release()});
}

void discard_incoming_settings() {
	settings_slot().reserve_stage();
	settings_slot().discard_staged();
}

void retire_swapped_out_settings() {
	if (settings_slot().displaced_held()) {
		settings_slot().reserve_displaced();
		settings_slot().retire_displaced();
	}
}

void clear_published_settings() noexcept {
	try {
		settings_slot().reserve_publish(nullptr);
		AudioExcludedSection section;
		settings_slot().publish(nullptr);
	} catch (...) {
		AudioExcludedSection section;
		(void)settings_slot().withdraw_unretired(); // let go of, not freed: no room to retire it
	}
}

const SettingsPart* newest_settings(const ::Song& song) noexcept {
	if (held_settings_for(song)) {
		return g_held.get();
	}
	if (const SettingsPart* staged = settings_slot().staged(); staged != nullptr && staged->song == &song) {
		return staged;
	}
	const SettingsPart* current = settings_slot().current();
	return current != nullptr && current->song == &song ? current : nullptr;
}

} // namespace deluge::model
