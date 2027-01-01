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

#include "model/project_bridge/mapping_queue.h"
#include "io/midi/mapping_index_stale.h"
#include "libdeluge/system.h"
#include "model/project_bridge/mapping_bridge.h"

namespace deluge::bridge {

namespace mapping_queue {

PendingOps& pendingOps() {
	static PendingOps pending;
	return pending;
}

void enqueue(PendingOp op) {
	PendingOps& pending = pendingOps();
	const size_t n = pending.count.load(std::memory_order_acquire);
	if (n < kPendingMappingOps) {
		pending.ops[n] = op;
		pending.count.store(n + 1, std::memory_order_release);
	}
	else {
		pending.overflowed.store(true, std::memory_order_release);
	}
	deluge::markMappingIndexStale();
}

} // namespace mapping_queue

void discardPendingMappingOps() {
	AudioExcludedSection section; // the render writes the queue
	mapping_queue::PendingOps& pending = mapping_queue::pendingOps();
	pending.count.store(0, std::memory_order_release);
	pending.overflowed.store(false, std::memory_order_release);
}

} // namespace deluge::bridge
