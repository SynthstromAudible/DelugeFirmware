//! The read loops behind `deluge_midi_read_ump`: the board's received DIN bytes and USB-MIDI 1.0 packets go through
//! `deluge_midi_wire`'s decoders into stamped UMP packets. Decoding happens here, on the reading task, so no interrupt
//! does more than it did; the device and the host share these loops over their own sources.

use deluge_midi_wire::{DinDecoder, Stamped, UsbDecoder};

/// DIN bytes read per call: the per-routine count the app has always read, kept so host goldens hold.
pub const DIN_BYTES_PER_READ: usize = 12;

/// Packets one USB-MIDI 1.0 packet can yield (a SysEx chunk and the chunk it closes).
const USB_PACKETS_PER_PACKET: usize = 2;

/// Takes up to [`DIN_BYTES_PER_READ`] bytes from `next`, each with its capture stamp, while `room` packets remain, and
/// passes each packet the decoder completes to `out`. A byte yields at most one packet, so none taken is lost.
/// Returns how many packets went to `out`.
pub fn read_din(
    decoder: &mut DinDecoder,
    room: usize,
    mut next: impl FnMut() -> Option<(u8, u32)>,
    mut out: impl FnMut(Stamped),
) -> usize {
    let mut written = 0;
    for _ in 0..DIN_BYTES_PER_READ {
        if written == room {
            break;
        }
        let Some((byte, stamp)) = next() else {
            break;
        };
        if let Some(packet) = decoder.push(byte, stamp) {
            out(packet);
            written += 1;
        }
    }
    written
}

/// Takes packets from `next`, each with its transfer's capture stamp, while at least two of `room` remain, and passes
/// each packet the decoder yields to `out`. Returns how many packets went to `out`.
pub fn read_usb(
    decoder: &mut UsbDecoder,
    room: usize,
    mut next: impl FnMut() -> Option<([u8; 4], u32)>,
    mut out: impl FnMut(Stamped),
) -> usize {
    let mut written = 0;
    while room - written >= USB_PACKETS_PER_PACKET {
        let Some((packet, stamp)) = next() else {
            break;
        };
        for decoded in decoder.push(packet, stamp).as_slice() {
            out(*decoded);
            written += 1;
        }
    }
    written
}
