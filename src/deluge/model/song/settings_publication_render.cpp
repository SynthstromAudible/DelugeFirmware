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
#include "model/topology/topology_publication.h"

namespace deluge::model {

namespace {
SettingsSlot g_settings;
} // namespace

SettingsSlot& settings_slot() noexcept {
	return g_settings;
}

void take_staged_settings(const ::Song& song) noexcept {
	if (!g_settings.take_staged([&](const SettingsPart& in) { return in.song == &song; })) {
		note_batch_part_declined(); // the next pass finds the published part behind the record, and stages it again
	}
}

void promote_incoming_settings(const ::Song& song) noexcept {
	(void)g_settings.take_staged([&](const SettingsPart& in) { return in.song == &song; });
}

const SettingsPart* played_settings(const ::Song& song) noexcept {
	const SettingsPart* current = g_settings.current();
	return current != nullptr && current->song == &song ? current : nullptr;
}

const SettingsPart* incoming_settings(const ::Song& song) noexcept {
	const SettingsPart* staged = g_settings.staged();
	return staged != nullptr && staged->song == &song ? staged : nullptr;
}

} // namespace deluge::model
