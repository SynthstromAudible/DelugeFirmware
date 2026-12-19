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
#include "project/capture_stores.h"

#include "project/baselines.h"
#include "project/doc_output.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::project {

Shared<DocOutput> OutputRecords::live(const Song& song, const Key& key) {
	return song.output_structure.version(key);
}
void OutputRecords::restore(Song& song, const Key& key, Shared<Record> version) {
	song.output_structure.restore(key, std::move(version));
}
OutputRecords::Noted OutputRecords::on_noted(Song& song, Noted noted) {
	return song.output_structure.by_id.on_noted(noted);
}

Shared<DocBaselines> BaselineRecords::live(const Song& song, const Key& key) {
	return song.baselines.by_owner.version(key);
}
void BaselineRecords::restore(Song& song, const Key& key, Shared<Record> version) {
	song.baselines.by_owner.restore(key, std::move(version));
}
BaselineRecords::Noted BaselineRecords::on_noted(Song& song, Noted noted) {
	return song.baselines.by_owner.on_noted(noted);
}

Shared<Track> TrackRecords::live(const Song& song, const Key& key) {
	return song.topology.track_version(key);
}
void TrackRecords::restore(Song& song, const Key& key, Shared<Record> version) {
	song.topology.restore_track(key, std::move(version));
}
TrackRecords::Noted TrackRecords::on_noted(Song& song, Noted noted) {
	return song.topology.on_track_noted(noted);
}

} // namespace deluge::project
