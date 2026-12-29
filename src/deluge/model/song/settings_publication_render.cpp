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
// The settings part's take, its promote at a swap and the render's read: the render runs them, so they stay in SRAM
// (the interaction tier also runs them with the render held off). Building and staging are settings_publication.cpp's.

#include "model/song/settings_publication.h"
#include "model/song/settings_publication_slot.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "processing/engines/audio_engine.h"

namespace deluge::model {

namespace {
SettingsSlot g_settings;
} // namespace

SettingsSlot& settings_slot() noexcept {
	return g_settings;
}

namespace {
/// @brief [audio] Takes the staged part of @p song, and plays its reverb from the next reverb block.
/// @return Whether it was taken.
bool take(const ::Song& song) noexcept {
	if (!g_settings.take_staged([&](const SettingsPart& in) { return in.song == &song; })) {
		return false;
	}
	const SettingsPart& part = *g_settings.current();
	AudioEngine::playReverbSettings(part.settings.get()->reverb, part.reverb_sidechain_sync_type);
	return true;
}
} // namespace

void take_staged_settings(const ::Song& song) noexcept {
	if (!take(song)) {
		note_batch_part_declined(); // the next pass finds the published part behind the record, and stages it again
	}
}

void promote_incoming_settings(const ::Song& song) noexcept {
	// With no incoming part (none could be built at the arm) or a declined take, the render plays the outgoing song's
	// reverb until the incoming song's first pass publishes its part
	static_cast<void>(take(song));
}

const SettingsPart* played_settings(const ::Song& song) noexcept {
	const SettingsPart* current = g_settings.current();
	return current != nullptr && current->song == &song ? current : nullptr;
}

const project::SongSettings& played_settings_record(const ::Song& song) noexcept {
	if (const SettingsPart* part = played_settings(song); part != nullptr) {
		return *part->settings.get();
	}
	return *song.project.settings.get();
}

const SettingsPart* incoming_settings(const ::Song& song) noexcept {
	const SettingsPart* staged = g_settings.staged();
	return staged != nullptr && staged->song == &song ? staged : nullptr;
}

} // namespace deluge::model
