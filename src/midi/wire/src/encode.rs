//! UMP packets to DIN bytes and to USB-MIDI 1.0 event packets.

use crate::fixed::FixedVec;
use crate::ump::{Sysex7Status, Ump, bytes_per_status, kind, sysex7_bytes};

/// UMP packets to DIN bytes, which carry no group.
///
/// - A voice or system message gives its status byte and the data bytes the status takes, with no running status.
/// - A SysEx chunk gives its bytes, after `F0` for a Start or Complete and before `F7` for an End or Complete.
/// - DIN carries one SysEx at a time. A Continue or End with no SysEx open is dropped: its bytes would otherwise land
///   under a receiver's running status as phantom messages. A message other than real-time ends the open SysEx, as
///   its status byte does at the receiver, and the rest of that SysEx is then dropped.
/// - A packet that doesn't conform, or isn't MIDI 1.0 content, gives nothing.
///
/// All-zero bytes is a valid encoder with no SysEx open, so it can live in zeroed memory.
#[derive(Clone, Copy, Debug, Default)]
pub struct DinEncoder {
    /// Whether a Start has gone out with no End yet.
    sysex_open: bool,
}

impl DinEncoder {
    /// An encoder with no SysEx open.
    #[must_use]
    pub const fn new() -> Self {
        Self { sysex_open: false }
    }

    /// Whether a SysEx is open: a Start has gone out with no End yet.
    #[must_use]
    pub const fn sysex_open(&self) -> bool {
        self.sysex_open
    }

    /// The DIN bytes `ump` sends: up to 8, a Complete chunk of 6 framed by `F0` and `F7`.
    pub fn push(&mut self, ump: &Ump) -> FixedVec<u8, 8> {
        let mut out = FixedVec::new();
        if !ump.is_conforming() {
            return out;
        }
        if let Some((status, bytes)) = sysex7_bytes(ump) {
            let opens = matches!(status, Sysex7Status::Complete | Sysex7Status::Start);
            let closes = matches!(status, Sysex7Status::Complete | Sysex7Status::End);
            if !opens && !self.sysex_open {
                return out; // a Continue or End with no SysEx open
            }
            if opens {
                out.push(0xF0);
            }
            for byte in bytes {
                out.push(byte);
            }
            if closes {
                out.push(0xF7);
            }
            self.sysex_open = !closes;
            return out;
        }
        let [status, data1, data2] = message_bytes(ump);
        if status < 0xF8 {
            self.sysex_open = false; // its status byte ends the SysEx at the receiver
        }
        out.push(status);
        for &byte in [data1, data2].iter().take(bytes_per_status(status) - 1) {
            out.push(byte);
        }
        out
    }
}

/// The status and data bytes of a conforming type 0x1 or 0x2 packet.
fn message_bytes(ump: &Ump) -> [u8; 3] {
    let [_, status, data1, data2] = ump.words[0].to_be_bytes();
    [status, data1, data2]
}

/// UMP packets to USB-MIDI 1.0 event packets, the group as the cable.
///
/// - A voice message takes its status's code index; song position takes 0x3, `F1` and `F3` take 0x2 (USB-MIDI 1.0),
///   and the single-byte system messages take 0xF.
/// - A SysEx goes out as `MIDICableUSB::sendSysex` packs it: three bytes with code index 0x4 while more follow,
///   then the last one to three with 0x5–0x7, `F0` and `F7` included. Each group keeps its own SysEx. An End or
///   Continue with no Start on its group is dropped; a Start while one is in progress abandons the old one unclosed.
/// - A packet that doesn't conform, or isn't MIDI 1.0 content, gives nothing.
///
/// All-zero bytes is a valid encoder with no SysEx in progress, so it can live in zeroed memory.
#[derive(Clone, Copy, Debug)]
pub struct UsbEncoder {
    /// Each group's SysEx in progress and the bytes it has not yet sent.
    sysex: [UsbCarry; 16],
}

/// A group's SysEx in progress: up to three bytes waiting to learn whether more follow.
#[derive(Clone, Copy, Debug)]
struct UsbCarry {
    /// Whether a Start has gone out with no End yet. A flag, not an `Option`, so zeroed is closed.
    open: bool,
    bytes: [u8; 3],
    len: usize,
}

impl UsbCarry {
    const CLOSED: Self = Self {
        open: false,
        bytes: [0; 3],
        len: 0,
    };
}

impl Default for UsbEncoder {
    fn default() -> Self {
        Self::new()
    }
}

impl UsbEncoder {
    /// An encoder with no SysEx in progress.
    #[must_use]
    pub const fn new() -> Self {
        Self {
            sysex: [UsbCarry::CLOSED; 16],
        }
    }

    /// Whether a SysEx is in progress on `group` (masked to four bits).
    #[must_use]
    pub const fn sysex_open(&self, group: u8) -> bool {
        self.sysex[(group & 0x0F) as usize].open
    }

    /// The event packets `ump` sends, each its four bytes in wire order: up to 4, when a chunk's bytes, `F0` and `F7`
    /// complete a carry and three more packets.
    pub fn push(&mut self, ump: &Ump) -> FixedVec<[u8; 4], 4> {
        let mut out = FixedVec::new();
        if !ump.is_conforming() {
            return out;
        }
        let group = ump.group();
        let cable = group << 4;
        if let Some((status, bytes)) = sysex7_bytes(ump) {
            let carry = &mut self.sysex[usize::from(group)];
            let opens = matches!(status, Sysex7Status::Complete | Sysex7Status::Start);
            let closes = matches!(status, Sysex7Status::Complete | Sysex7Status::End);
            if opens {
                *carry = UsbCarry {
                    open: true,
                    ..UsbCarry::CLOSED
                };
            }
            if !carry.open {
                return out; // an End or Continue with no Start
            }
            let framed = opens
                .then_some(0xF0)
                .into_iter()
                .chain(bytes)
                .chain(closes.then_some(0xF7));
            for byte in framed {
                if carry.len == carry.bytes.len() {
                    let [a, b, c] = carry.bytes;
                    out.push([cable | 0x4, a, b, c]);
                    carry.len = 0;
                }
                carry.bytes[carry.len] = byte;
                carry.len += 1;
            }
            if closes {
                let mut packet = [cable | (0x4 + carry.len as u8), 0, 0, 0];
                packet[1..=carry.len].copy_from_slice(&carry.bytes[..carry.len]);
                out.push(packet);
                *carry = UsbCarry::CLOSED;
            }
            return out;
        }
        let [status, data1, data2] = message_bytes(ump);
        let code_index = match status {
            _ if ump.kind() == kind::MIDI1_VOICE => status >> 4,
            0xF2 => 0x3,
            0xF1 | 0xF3 => 0x2,
            _ => 0xF,
        };
        out.push([cable | code_index, status, data1, data2]);
        out
    }
}

#[cfg(test)]
mod tests {
    use std::vec::Vec;

    use super::{DinEncoder, UsbEncoder};
    use crate::{DinDecoder, Sysex7Status, Ump, UsbDecoder, message_to_ump, sysex7};

    /// A small xorshift generator: the test needs no dependency.
    struct Rng(u32);

    impl Rng {
        fn next(&mut self) -> u32 {
            self.0 ^= self.0 << 13;
            self.0 ^= self.0 >> 17;
            self.0 ^= self.0 << 5;
            self.0
        }

        fn below(&mut self, n: u32) -> u32 {
            self.next() % n
        }
    }

    /// A SysEx body as the decoders chunk it: Complete up to 6 bytes, else Start, Continues and an End of 1–6.
    fn chunks(group: u8, body: &[u8]) -> Vec<Ump> {
        if body.len() <= 6 {
            return std::vec![sysex7(group, Sysex7Status::Complete, body)];
        }
        let parts: Vec<&[u8]> = body.chunks(6).collect();
        let last = parts.len() - 1;
        parts
            .iter()
            .enumerate()
            .map(|(i, part)| {
                let status = match i {
                    0 => Sysex7Status::Start,
                    _ if i == last => Sysex7Status::End,
                    _ => Sysex7Status::Continue,
                };
                sysex7(group, status, part)
            })
            .collect()
    }

    /// A random stream the decoders could have produced on `groups`: voice and system messages, and SysEx whose
    /// chunks interleave only with real-time messages and with other groups' packets.
    fn stream(rng: &mut Rng, groups: u8) -> Vec<Ump> {
        const SYSTEM: [u8; 10] = [0xF1, 0xF2, 0xF3, 0xF6, 0xF8, 0xFA, 0xFB, 0xFC, 0xFE, 0xFF];
        let mut queues: Vec<Vec<Ump>> = (0..groups).map(|_| Vec::new()).collect();
        let mut out = Vec::new();
        for _ in 0..400 {
            let group = rng.below(u32::from(groups)) as u8;
            let queue = &mut queues[usize::from(group)];
            if let Some(chunk) = (!queue.is_empty()).then(|| queue.remove(0)) {
                out.push(chunk);
                if rng.below(4) == 0 {
                    out.push(message_to_ump(0xF8, 0, 0, group).unwrap());
                }
                continue;
            }
            let (a, b) = (rng.below(128) as u8, rng.below(128) as u8);
            match rng.below(3) {
                0 => out.push(message_to_ump(0x80 + rng.below(0x70) as u8, a, b, group).unwrap()),
                1 => out.push(message_to_ump(SYSTEM[rng.below(10) as usize], a, b, group).unwrap()),
                _ => {
                    let body: Vec<u8> = (0..rng.below(20)).map(|_| rng.below(128) as u8).collect();
                    *queue = chunks(group, &body);
                }
            }
        }
        for queue in queues {
            out.extend(queue);
        }
        out
    }

    /// A group's SysEx chunks and its other packets, each in order. A decoder holds a chunk until the byte after it
    /// shows whether more follow, so a real-time message just after a chunk may come back ahead of it; each kind
    /// keeps its own order.
    fn split(stream: &[Ump], group: u8) -> (Vec<Ump>, Vec<Ump>) {
        stream
            .iter()
            .filter(|u| u.group() == group)
            .partition(|u| u.kind() == crate::kind::DATA64)
    }

    #[test]
    fn round_trip_is_stable() {
        for seed in 1..=50u32 {
            let mut rng = Rng(seed.wrapping_mul(2_654_435_761));
            let din_stream = stream(&mut rng, 1);
            let (mut encoder, mut din) = (DinEncoder::new(), DinDecoder::new());
            let back: Vec<Ump> = din_stream
                .iter()
                .flat_map(|u| encoder.push(u))
                .filter_map(|b| din.push(b, 0))
                .map(|s| s.ump)
                .collect();
            assert_eq!(split(&back, 0), split(&din_stream, 0), "DIN, seed {seed}");
            assert_eq!(back.len(), din_stream.len(), "DIN, seed {seed}");

            let usb_stream = stream(&mut rng, 4);
            let (mut encoder, mut usb) = (UsbEncoder::new(), UsbDecoder::new());
            let back: Vec<Ump> = usb_stream
                .iter()
                .flat_map(|u| encoder.push(u))
                .flat_map(|p| usb.push(p, 0))
                .map(|s| s.ump)
                .collect();
            for group in 0..4 {
                assert_eq!(
                    split(&back, group),
                    split(&usb_stream, group),
                    "USB group {group}, seed {seed}"
                );
            }
            assert_eq!(back.len(), usb_stream.len(), "USB, seed {seed}");
        }
    }

    #[test]
    fn sysex_open_reports_a_start_until_its_end() {
        let mut din = DinEncoder::new();
        let mut usb = UsbEncoder::new();
        let start = sysex7(3, Sysex7Status::Start, &[1, 2]);
        let end = sysex7(3, Sysex7Status::End, &[3]);
        din.push(&start);
        usb.push(&start);
        assert!(din.sysex_open());
        assert!(usb.sysex_open(3));
        assert!(!usb.sysex_open(2), "only its own group");
        din.push(&end);
        usb.push(&end);
        assert!(!din.sysex_open());
        assert!(!usb.sysex_open(3));
    }

    #[test]
    fn zeroed_encoders_are_new_encoders() {
        // The device keeps its encoders in zeroed memory.
        // SAFETY: every field is an integer, a bool or an array of them; zero is false and 0.
        let (din, usb): (DinEncoder, UsbEncoder) = unsafe { core::mem::zeroed() };
        assert!(!din.sysex_open());
        assert!((0..16).all(|g| !usb.sysex_open(g)));
        let mut usb = usb;
        assert!(usb.push(&sysex7(0, Sysex7Status::End, &[1])).is_empty());
    }
}
