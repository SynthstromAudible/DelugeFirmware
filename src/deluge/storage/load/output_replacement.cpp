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

#include "storage/load/output_replacement.h"
#include "model/action/reversion.h"
#include "storage/browse/folder_import.h"
#include "storage/browse/sample_claim.h"
#include "storage/load/instrument_load.h"
#include "storage/load/pattern_loader.h"
#include "storage/load/randomize_drums.h"
#include "storage/load/song_loader.h"

using deluge::model::reversion;
using deluge::storage::browse::folderImport;
using deluge::storage::browse::sampleClaim;
using deluge::storage::load::randomizeDrums;

using deluge::storage::load::songLoader;

namespace deluge::storage::load {

bool anOutputMayBeReplaced() {
	return instrumentLoad.inFlight() || patternLoader.inFlight() || reversion.inFlight() || songLoader.loadInFlight()
	       || randomizeDrums.inFlight() || sampleClaim.inFlight() || folderImport.inFlight();
}

} // namespace deluge::storage::load
