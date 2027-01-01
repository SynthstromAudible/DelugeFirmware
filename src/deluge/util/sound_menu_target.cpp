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
/// @brief The sound menu's published target (`util/sound_menu_open.h`): what `publishMenuTarget` stores and the audio
///        tier reads as automation plays, so it stays in SRAM, away from the rest of the browser host.

#include "model/lane_owner.h"
#include "model/packed_owner.h"
#include "project/owner_key.h"
#include "project/owner_key_cell.h"
#include "util/sound_menu_open.h"
import std.compat;

namespace {
/// What `publishMenuTarget` last published. Playback automation reads it on the audio tier, so it is one lock-free
/// word: an owner is its pointer and its alternative's index.
std::atomic<uint64_t> publishedOwner{0};
static_assert(std::atomic<uint64_t>::is_always_lock_free);
std::atomic<ParamManagerForTimeline*> publishedParams{nullptr};
deluge::project::OwnerKeyCell publishedOwnerKey;
} // namespace

void deluge::gui::ui::publishSoundMenuTarget(const deluge::model::LaneOwner& owner, ParamManagerForTimeline* params,
                                             const std::optional<deluge::project::OwnerKey>& key) {
	publishedOwner.store(deluge::model::pack_owner(owner), std::memory_order_relaxed);
	publishedParams.store(params, std::memory_order_relaxed);
	publishedOwnerKey.store(key);
}

deluge::model::LaneOwner deluge::gui::ui::sound_menu_owner() {
	return deluge::model::unpack_owner(publishedOwner.load(std::memory_order_relaxed));
}

ParamManagerForTimeline* deluge::gui::ui::soundMenuStackParams() {
	return publishedParams.load(std::memory_order_relaxed);
}

std::optional<deluge::project::OwnerKey> deluge::gui::ui::soundMenuOwner() {
	return publishedOwnerKey.load();
}
