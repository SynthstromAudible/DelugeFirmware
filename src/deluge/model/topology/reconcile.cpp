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

#include "model/topology/reconcile.h"

#include "model/clip/clip_reconciler.h"
#include "model/instrument/kit_reconciler.h"
#include "model/song/song.h"
#include "model/song/track_reconciler.h"

namespace deluge::model {

void reconcile(::Song& song) {
	reconcile_tracks(song);
	reconcile_clips(song);
	reconcile_kit_rows(song);
	song.live.parked.park_handed_in(song); // an output whose track went, with no caller taking it
}

} // namespace deluge::model
