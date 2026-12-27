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

/// libdeluge/events.h — the C interface of deluge-sdk's `deluge-events` crate (feature `c-abi`): decoding and
/// rendering one event's arguments against its site record, and the record layouts both sides write. The host
/// builds' log sink calls it; the device never links it.
#ifndef LIBDELUGE_EVENTS_H
#define LIBDELUGE_EVENTS_H

#include "libdeluge/abi.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Argument type codes: one byte per argument in a site's signature.
enum {
	DELUGE_EVENTS_U8 = 1,
	DELUGE_EVENTS_U16 = 2,
	DELUGE_EVENTS_U32 = 3,
	DELUGE_EVENTS_U64 = 4,
	DELUGE_EVENTS_I8 = 5,
	DELUGE_EVENTS_I16 = 6,
	DELUGE_EVENTS_I32 = 7,
	DELUGE_EVENTS_I64 = 8,
	DELUGE_EVENTS_BOOL = 9,
	DELUGE_EVENTS_F32 = 10,
	DELUGE_EVENTS_F64 = 11,
	DELUGE_EVENTS_STR = 12,
};

/// Event kinds, by what a frame's payload holds after its site id and time.
enum {
	/// A log line: its arguments.
	DELUGE_EVENTS_KIND_LOG = 1,
	/// A contract violation, after which the device halts: its arguments.
	DELUGE_EVENTS_KIND_CONTRACT = 2,
	/// A synchronous span. Its begin frame holds its arguments (the slice's name) then the context id; its end frame
	/// holds only the context id, its top bit set. Context ids: the tier (0 interaction, 1 storage, 2 audio); 16 to 127
	/// are reserved for interrupt contexts.
	DELUGE_EVENTS_KIND_SPAN = 3,
	/// One sample of a counter track: its single value.
	DELUGE_EVENTS_KIND_COUNTER = 4,
	/// A stat's report: count, min and max (each uint32), then sum (uint64).
	DELUGE_EVENTS_KIND_STAT = 5,
};

/// Levels, lowest first.
enum {
	DELUGE_EVENTS_TRACE = 0,
	DELUGE_EVENTS_DEBUG = 1,
	DELUGE_EVENTS_INFO = 2,
	DELUGE_EVENTS_WARN = 3,
	DELUGE_EVENTS_ERROR = 4,
	DELUGE_EVENTS_OFF = 5,
};

/// A channel's loaded record in `.deluge.channels` (device builds): the FNV-1a hash of its name, and the address of
/// its runtime level (one byte, a DELUGE_EVENTS_* level). Setting a level by hash sets every record with that hash, so
/// a C++ channel and a Rust channel of one name move together.
typedef struct DelugeEventsChannel {
	uint32_t hash;
	void* level;
} DelugeEventsChannel;

/// The section of a channel's name record (device builds; never loaded): `[length u8][name…]`, byte-aligned, one per
/// channel definition; a zero byte between records is padding. A host lists an image's channels by these and hashes
/// each name (FNV-1a) to find its DelugeEventsChannel records. C++ channels and Rust's `dlog::channel!` write them; a
/// name both declare appears twice.
#define DELUGE_EVENTS_CHANNEL_NAMES_SECTION ".deluge.channel_names"

/// A stat's accumulator: in `.deluge.stats` on the device (loaded, and walked at each heartbeat), in the host sink's
/// list on a host. One context adds to it in place; the platform reports it as a stat frame (its site id, then count,
/// min, max and sum) and resets it.
typedef struct DelugeStat {
	uintptr_t site;    ///< The stat's site id, set by its first add; 0 until then, and such a stat is not reported.
	void* level;       ///< Its channel's runtime level (one byte, a DELUGE_EVENTS_* level): reported only at trace.
	uint32_t count;    ///< Samples added since the last report.
	uint32_t min;      ///< The least sample; UINT32_MAX when count is 0.
	uint32_t max;      ///< The greatest sample.
	uint32_t reserved; ///< Zero: puts sum on its 8-byte boundary on every target.
	uint64_t sum;      ///< The samples' sum.
} DelugeStat;

/// One call site's record in host form: what a frame's argument bytes mean.
typedef struct DelugeEventsSite {
	uint8_t kind;             ///< A DELUGE_EVENTS_KIND_* value.
	uint8_t level;            ///< A level, DELUGE_EVENTS_TRACE … DELUGE_EVENTS_ERROR.
	uint8_t arg_count;        ///< Entries in arg_types.
	uint8_t reserved;         ///< Zero.
	const uint8_t* arg_types; ///< One DELUGE_EVENTS_* type code per argument, in order.
	const char* channel;      ///< The channel's name, not NUL-terminated.
	size_t channel_len;       ///< Bytes in channel.
	const char* format;       ///< The format text, not NUL-terminated.
	size_t format_len;        ///< Bytes in format.
	const char* file;         ///< The call site's file, not NUL-terminated; null when the record carries no location.
	size_t file_len;          ///< Bytes in file.
	uint32_t line;            ///< The call site's line.
} DelugeEventsSite;

/// Reserved site ids: the event stream's frames that no call-site record describes.
enum {
	DELUGE_EVENTS_SITE_HEARTBEAT = 0,
	DELUGE_EVENTS_SITE_DROP = 1,
	DELUGE_EVENTS_SITE_RUST_LOG = 2,
	DELUGE_EVENTS_SITE_PANIC = 3,
	DELUGE_EVENTS_SITE_TEXT = 4,
	DELUGE_EVENTS_SITE_BACKTRACE = 5,
	/// An inline site record, for a stream read with no ELF: `[id LEB128][kind u8][level u8][arg_count u8][arg types…]
	/// [channel_len u8][channel…][format_len u16 LE][format…]`, then, for a record that carries its location,
	/// `[file_len u16 LE][file…][line u32 LE]`.
	DELUGE_EVENTS_SITE_RECORD = 6,
	DELUGE_EVENTS_FIRST_RECORD = 16,
};

/// A backtrace frame's payload, after its site id: `[flags u8][count u8][pc u32 LE × count]`, innermost first. It
/// follows the violation, panic or fault it traces.
enum {
	DELUGE_EVENTS_BACKTRACE_SCANNED = 1,   ///< flags: the PCs are a stack scan's guesses, not an unwind's frames.
	DELUGE_EVENTS_BACKTRACE_TRUNCATED = 2, ///< flags: the stack held more frames than the frame carries.
	DELUGE_EVENTS_BACKTRACE_MAX = 48,      ///< The most PCs a frame carries: 195 bytes of body, under a frame's 255.
};

/// A device-form call-site record's header, in `.deluge.sites` at the record's id. Then come arg_count type codes,
/// channel_len channel bytes and format_len format bytes; with DELUGE_EVENTS_SITE_HAS_LOCATION, then at the next 2-byte
/// boundary the file's length (u16) and the file, and at the next 4-byte boundary the line (u32). The next record
/// starts at a 4-byte boundary.
typedef struct DelugeEventsDeviceSite {
	uint32_t at;         ///< The call site's address: a label in the calling code, for symbolizing.
	uint8_t kind;        ///< A DELUGE_EVENTS_KIND_* value.
	uint8_t level;       ///< A level, DELUGE_EVENTS_TRACE … DELUGE_EVENTS_ERROR.
	uint8_t arg_count;   ///< Type codes after the header.
	uint8_t channel_len; ///< Channel bytes after the type codes.
	uint16_t format_len; ///< Format bytes after the channel.
	uint16_t flags;      ///< DELUGE_EVENTS_SITE_* flags.
} DelugeEventsDeviceSite;

/// DelugeEventsDeviceSite's flags.
enum {
	DELUGE_EVENTS_SITE_HAS_LOCATION = 1, ///< The record carries its call site's file and line after its format.
};

/// One decoded argument. Only the member type selects is meaningful.
typedef struct DelugeEventsValue {
	uint8_t type_code; ///< A DELUGE_EVENTS_* type code; 0 when the field was not found.
	uint64_t u;        ///< DELUGE_EVENTS_U8 … DELUGE_EVENTS_U64.
	int64_t i;         ///< DELUGE_EVENTS_I8 … DELUGE_EVENTS_I64.
	double f;          ///< DELUGE_EVENTS_F32, DELUGE_EVENTS_F64.
	bool b;            ///< DELUGE_EVENTS_BOOL.
	const char* text;  ///< DELUGE_EVENTS_STR: points into the caller's args bytes; not NUL-terminated.
	size_t text_len;   ///< Bytes in text.
} DelugeEventsValue;

/// [task] Render @p site's format with the arguments in @p args as text, snprintf-style: at most @p capacity - 1 bytes
/// and a NUL go to @p out (nothing when @p capacity is 0). Malformed arguments render as a marked message, never fail.
/// @return The full text's length, without the NUL.
size_t deluge_events_render_text(const DelugeEventsSite* site, const uint8_t* args, size_t args_len, char* out,
                                 size_t capacity) DELUGE_NOEXCEPT;

/// [task] As deluge_events_render_text, rendering one JSON object:
/// `{"channel":…,"level":…,"text":…,"fields":{name-or-index: value,…}}`.
size_t deluge_events_render_json(const DelugeEventsSite* site, const uint8_t* args, size_t args_len, char* out,
                                 size_t capacity) DELUGE_NOEXCEPT;

/// [task] Find the argument a placeholder named @p name (or, for an unnamed one, its decimal index) carries.
/// @return Whether it was found; @p out is filled when it was, and its type_code set to 0 when it was not.
bool deluge_events_field(const DelugeEventsSite* site, const uint8_t* args, size_t args_len, const char* name,
                         size_t name_len, DelugeEventsValue* out) DELUGE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_EVENTS_H
