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

/// libdeluge/trace.h — the event stream: where a log call's frame goes, and the stream's clock.
///
/// The device's platform frames each body into its event ring; a host build's sink decodes it back to its record.
#ifndef LIBDELUGE_TRACE_H
#define LIBDELUGE_TRACE_H

#include "abi.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// [task] [audio] [isr] Hand one event frame's body (its site id as LEB128, then the packed arguments) to the
/// platform's event stream, which stamps the time and frames it. Never blocks; a frame the stream has no room for is
/// dropped and counted.
void deluge_trace_emit(const uint8_t* body, size_t length) DELUGE_NOEXCEPT;

/// [task] [audio] [isr] The event stream's clock: a monotonic 64-bit tick count.
uint64_t deluge_trace_now(void) DELUGE_NOEXCEPT;

/// [task] Set the runtime level of every channel whose name hashes to @p hash (FNV-1a, 32-bit) to @p level (a
/// DELUGE_EVENTS_* level; past OFF is OFF). A call below its channel's level returns before it writes. The device
/// answers with a CHANNEL-LEVEL event naming how many records it set.
void deluge_trace_set_level(uint32_t hash, uint8_t level) DELUGE_NOEXCEPT;

/// [task] Move whole frames from the event ring into @p out (at most @p capacity bytes) and free their room: the
/// reader the MIDI debug cable uses in place of a probe. A probe moves the same read offset, so the two must not read
/// at once: either may skip or repeat the other's frames. A probe goes on reading for some seconds after its session
/// ends.
/// @return the bytes written to @p out; 0 when the ring is empty, and in host builds.
size_t deluge_trace_drain(uint8_t* out, size_t capacity) DELUGE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_TRACE_H
