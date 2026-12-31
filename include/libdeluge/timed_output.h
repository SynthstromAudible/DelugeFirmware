/*
 * Copyright © 2014-2025 Synthstrom Audible Limited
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

/// libdeluge/timed_output.h — MIDI, CV and gate output delivered at play-timeline stamps.
///
/// A stamp is a frame on the play timeline: the codec's frames counted from the drive's first
/// block, a wrapping 32-bit count compared only by signed difference — the timeline capture stamps
/// are on (see deluge_audio_stamp_to_render_offset). The board sends each event when the codec
/// plays its stamp's frame. A stamp at or behind the play position, or further ahead than the
/// output latency, goes at once; so does DELUGE_STAMP_NOW, which is also the newest decision for
/// its CV or gate channel and so replaces what that channel has queued. Every call sends whatever
/// is already due before it returns.
///
/// MIDI is written as UMP packets (deluge_midi_write_ump) and encoded for the port's wire as it is
/// queued: DIN bytes, or USB-MIDI 1.0 event packets with the group as the cable. A SysEx is written
/// in batches as room comes back (deluge_midi_write_room counts bytes of MIDI 1.0 stream); while
/// one is open, other messages on its wire wait for its end, in order with their stamps, real-time
/// messages excepted.
#ifndef LIBDELUGE_TIMED_OUTPUT_H
#define LIBDELUGE_TIMED_OUTPUT_H

#include "abi.h"
#include "midi_io.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// The stamp for "as soon as possible": before every timed event. Never a real frame's stamp.
#define DELUGE_STAMP_NOW 0u

/// The stamp of the sample `offset_frames` after the first sample of the block being rendered
/// (between renders: of the next block to render). Never DELUGE_STAMP_NOW. [task] [audio]
uint32_t deluge_audio_render_offset_to_stamp(uint32_t offset_frames) DELUGE_NOEXCEPT;

/// The stamp of the frame the codec is playing now: when something sent as soon as possible goes out. Never
/// DELUGE_STAMP_NOW. [task] [audio] [isr]
uint32_t deluge_audio_play_stamp(void) DELUGE_NOEXCEPT;

/// A UMP packet to send: type 0x1 system, 0x2 MIDI 1.0 voice or 0x3 SysEx7; unused words are 0. The group is the
/// USB-MIDI cable; DIN ignores it.
typedef struct DelugeUmpPacket {
	uint32_t words[4];
} DelugeUmpPacket;

/// Queue `count` packets on `port` to start at `stamp`, encoded for the port's wire as they are queued: one message,
/// or one SysEx batch (type 0x3 packets, a part of one SysEx). A batch is queued whole or not at all, so the same
/// packets can be written again, fewer, when the port has room. A message written while a SysEx is open on its wire
/// (DIN: any; USB: its group's) waits, in order and with its stamp, until that SysEx ends; real-time messages do not
/// wait. Returns false, queuing nothing, if the port lacks room, is not connected, or (a USB port) holds a connection
/// the app has not accepted (midi_io.h's deluge_midi_endpoint_accept). A USB port's queue and open SysExs belong to
/// the connection the app accepted: when it ends, or the app accepts another (or lets it go), what was queued for it
/// is dropped and the next SysEx starts clean. A hosted USB-MIDI slot's port (midi_io.h's deluge_midi_usb_host_port)
/// is timed as the others are. [task] [audio]
bool deluge_midi_write_ump(DelugeMidiPort port, const DelugeUmpPacket* packets, uint32_t count,
                           uint32_t stamp) DELUGE_NOEXCEPT;

/// Bytes of MIDI 1.0 stream `port` can take now: the DIN queue's free bytes, the USB queue's free packets times three;
/// 0 for a port that is not connected or holds a connection the app has not accepted. [task] [audio]
uint32_t deluge_midi_write_room(DelugeMidiPort port) DELUGE_NOEXCEPT;

/// CV `channel`'s DAC word `value` reaches the DAC by `stamp`. Returns false if its queue is full.
/// [task] [audio]
bool deluge_out_cv_at(uint8_t channel, uint16_t value, uint32_t stamp) DELUGE_NOEXCEPT;

/// Gate `channel`'s pin goes to `level` at `stamp`, never before the CV word queued on the same
/// channel for a stamp at or before it has reached the DAC. Returns false if its queue is full.
/// [task] [audio]
bool deluge_out_gate_at(uint8_t channel, bool level, uint32_t stamp) DELUGE_NOEXCEPT;

/// Gate `channel`'s pin goes to `level` as soon as possible, dropping the edges queued for it and
/// not waiting for its CV: a gate switched off at once. [task] [audio]
bool deluge_out_gate_now(uint8_t channel, bool level) DELUGE_NOEXCEPT;

/// The timed output service's counts since boot.
typedef struct DelugeOutStats {
	uint32_t late;             ///< events sent more than a sample after their stamp (a hosted device's included)
	uint32_t dropped;          ///< events refused because a queue was full (a hosted device's included)
	uint32_t cv_late;          ///< CV words among `late` (on the Deluge, held off by a display frame on the shared bus)
	uint32_t display_deferred; ///< display frames that waited for a gap between CV writes
	uint32_t display_forced;   ///< display frames sent without a gap after waiting their longest
	uint32_t fires; ///< the service's runs: after every submit (this read too) and at every timer interrupt (wraps)
	uint32_t timer_fires; ///< those at an output timer interrupt (none on the host; wraps)
	uint32_t fires_idle;  ///< fires that left nothing scheduled (wraps)
	/// Fires that left a retry pending (the fire may come back sooner, for something due first), by why (each wraps):
	uint32_t retries_cv;            ///< a due CV word found the bus busy
	uint32_t retries_gate;          ///< a due gate edge waits for its CV word
	uint32_t retries_din;           ///< DIN short of room, its fire share spent, or held messages released
	uint32_t retries_computer;      ///< the same for the computer's port
	uint32_t retries_computer_full; ///< those of the computer's whose link had no room: its retry a USB frame on
	uint32_t retries_hosted;        ///< the same as DIN's for any hosted port
} DelugeOutStats;

/// Fill `out` with the service's counts. [task]
void deluge_out_stats(DelugeOutStats* out) DELUGE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_TIMED_OUTPUT_H
