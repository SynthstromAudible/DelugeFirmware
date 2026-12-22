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
#include "deluge_base_events.h"
#include <stdbool.h>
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

/// [task] [audio] [isr] Hand a span frame's body (its site id as LEB128, then, on its begin frame, the packed
/// arguments) to the event stream, which appends the caller's context id (its tier, DELUGE_TIER_*; ids 16 to 127 are
/// reserved for interrupt contexts) with the top bit set when @p end, then stamps and frames it as deluge_trace_emit
/// does. A span inside an interrupt handler is on the track of the tier it interrupted.
void deluge_trace_emit_span(const uint8_t* body, size_t length, bool end) DELUGE_NOEXCEPT;

/// [task] [audio] Copy @p stat into @p out and reset it (count, max and sum to 0, min to UINT32_MAX), interrupts
/// masked for the copy so an audio-tier add is never torn.
/// @return false, @p out untouched, when the stat has never been added to (its site is 0).
bool deluge_stat_take(DelugeStat* stat, DelugeStat* out) DELUGE_NOEXCEPT;

/// [task] Report every stat whose channel is at trace and that has samples since its last report as a stat frame,
/// and reset it.
void deluge_stats_report_now(void) DELUGE_NOEXCEPT;

/// The calls deluge_trace_bench_platform times: an empty loop, a log line below its channel's level, a span below
/// trace, a log line (one argument), a span (begin and end), a counter and a stat add.
#define DELUGE_TRACE_BENCH_EMPTY 0u
#define DELUGE_TRACE_BENCH_LOG_GATED 1u
#define DELUGE_TRACE_BENCH_SPAN_GATED 2u
#define DELUGE_TRACE_BENCH_LOG 3u
#define DELUGE_TRACE_BENCH_SPAN 4u
#define DELUGE_TRACE_BENCH_COUNTER 5u
#define DELUGE_TRACE_BENCH_STAT 6u

/// [task] The DSP bench's measure of the platform's own event sites, beside the app's: @p calls calls of @p kind
/// (DELUGE_TRACE_BENCH_*) on the platform's `bench` channel, which it sets to the level the kind needs and leaves
/// there (trace after a stat, so a report shows the adds landed). Defined only on the device at the trace floor.
void deluge_trace_bench_platform(uint32_t kind, uint32_t calls) DELUGE_NOEXCEPT;

/// [task] Whether the platform reports the stats at each heartbeat (on at boot): a tool that takes them itself, per
/// phase, turns it off.
void deluge_stats_set_reporting(bool on) DELUGE_NOEXCEPT;

/// [task] [audio] Host only: put channel @p name (@p length bytes, alive for the program) of another library — the
/// platform's Rust sites — under the host's level rules (`DELUGE_LOG`, deluge_trace_set_level), as its own channels
/// are. @p level is the channel's runtime level, one atomic byte (a DELUGE_EVENTS_* level), alive for the program. On
/// the device the platform finds such channels in `.deluge.channels` instead. Defined by the host log sink.
void deluge_log_register_channel(const char* name, size_t length, void* level) DELUGE_NOEXCEPT;

/// [task] [audio] Host only: add @p stat, of another library and alive for the program, to the stats the host
/// reports. On the device the platform finds such stats in `.deluge.stats` instead. Defined by the host log sink.
void deluge_stat_register(DelugeStat* stat) DELUGE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_TRACE_H
