//! USB-MIDI 1.0 event packets to stamped UMP packets.

use crate::fixed::FixedVec;
use crate::ump::{Stamped, Sysex7Status, Ump, bytes_per_status, message_to_ump, sysex7};

/// The packets a stream of USB-MIDI 1.0 event packets carries, decoded one event packet at a time. The cable number
/// becomes the group.
///
/// - Voice code indexes 0x8–0xE take the kind from the code index and the channel from the status byte. A used data
///   byte with the high bit set drops that packet alone; unused bytes are never checked and go out as 0.
/// - Code indexes 0x2 and 0x3 carry only their matching system-common statuses; code index 0xF only `F6` and the
///   defined real-time bytes. Code index 0x5 carries real-time (some hosts send it there), a tune request, or the end
///   of a SysEx.
/// - SysEx (code indexes 0x4–0x7) goes out as type 0x3 chunks of up to 6 bytes, without `F0`/`F7`, kept apart per
///   cable. It starts at a packet whose first byte is `F0`, discarding any SysEx in progress on that cable unclosed. A
///   continuation with no start is dropped, and so is a whole SysEx holding a byte of `0x80` or above or ending in
///   anything but `F7`. A tune request in a code index 0x5 packet aborts a SysEx in progress; any other message leaves
///   it going.
#[derive(Clone, Copy, Debug)]
pub struct UsbDecoder {
    /// The SysEx in progress on each cable, if any.
    sysex: [Option<SysexCarry>; 16],
}

/// The bytes of a SysEx not yet sent.
#[derive(Clone, Copy, Debug, Default)]
struct SysexCarry {
    bytes: [u8; 6],
    len: usize,
    /// Whether a Start has gone out for this message.
    started: bool,
}

/// A packet's code index number.
mod cin {
    pub const TWO_BYTE_SYSTEM: u8 = 0x2;
    pub const THREE_BYTE_SYSTEM: u8 = 0x3;
    pub const SYSEX_CONTINUES: u8 = 0x4;
    pub const SINGLE_BYTE_OR_SYSEX_ENDS_1: u8 = 0x5;
    pub const SYSEX_ENDS_2: u8 = 0x6;
    pub const SYSEX_ENDS_3: u8 = 0x7;
    pub const SINGLE_BYTE: u8 = 0xF;
}

impl Default for UsbDecoder {
    fn default() -> Self {
        Self::new()
    }
}

impl UsbDecoder {
    /// A decoder with no SysEx in progress.
    #[must_use]
    pub const fn new() -> Self {
        Self { sysex: [None; 16] }
    }

    /// Takes the next event packet, its four bytes in wire order, which arrived at `stamp`.
    ///
    /// Returns the packets it completes, each stamped with `stamp`: at most two, when a SysEx's last packet sends both
    /// a full chunk and the End.
    pub fn push(&mut self, packet: [u8; 4], stamp: u32) -> FixedVec<Stamped, 2> {
        let [header, status, data1, data2] = packet;
        let group = header >> 4;
        let mut out = FixedVec::new();
        let mut send = |ump: Option<Ump>| {
            if let Some(ump) = ump {
                out.push(Stamped { stamp, ump });
            }
        };
        match header & 0x0F {
            cin::TWO_BYTE_SYSTEM if matches!(status, 0xF1 | 0xF3) && data1 < 0x80 => {
                send(message_to_ump(status, data1, 0, group));
            }
            cin::THREE_BYTE_SYSTEM if status == 0xF2 && (data1 | data2) < 0x80 => {
                send(message_to_ump(status, data1, data2, group));
            }
            cin::SYSEX_CONTINUES => self.sysex(group, &[status, data1, data2], false, &mut send),
            cin::SINGLE_BYTE_OR_SYSEX_ENDS_1 if status >= 0xF8 => {
                send(message_to_ump(status, 0, 0, group))
            }
            cin::SINGLE_BYTE_OR_SYSEX_ENDS_1 if status == 0xF6 => {
                self.sysex[usize::from(group)] = None;
                send(message_to_ump(status, 0, 0, group));
            }
            cin::SINGLE_BYTE_OR_SYSEX_ENDS_1 => self.sysex(group, &[status], true, &mut send),
            cin::SYSEX_ENDS_2 => self.sysex(group, &[status, data1], true, &mut send),
            cin::SYSEX_ENDS_3 => self.sysex(group, &[status, data1, data2], true, &mut send),
            cin::SINGLE_BYTE if status == 0xF6 || status >= 0xF8 => {
                send(message_to_ump(status, 0, 0, group))
            }
            voice @ 0x8..=0xE => {
                let status = (voice << 4) | (status & 0x0F);
                let used = if bytes_per_status(status) == 3 {
                    data1 | data2
                } else {
                    data1
                };
                if used < 0x80 {
                    send(message_to_ump(status, data1, data2, group));
                }
            }
            _ => {} // reserved code indexes 0x0 and 0x1, and what the guards above refuse
        }
        out
    }

    /// Takes a SysEx packet's bytes on `group`; `ends` for code indexes 0x5–0x7.
    fn sysex(&mut self, group: u8, bytes: &[u8], ends: bool, send: &mut impl FnMut(Option<Ump>)) {
        let slot = &mut self.sysex[usize::from(group)];
        let body = match bytes.split_first() {
            Some((0xF0, rest)) => {
                *slot = Some(SysexCarry::default());
                rest
            }
            _ if slot.is_none() => return, // a continuation with no start
            _ => bytes,
        };
        let payload = if ends {
            match body.split_last() {
                Some((0xF7, payload)) => payload,
                _ => {
                    *slot = None; // an end without F7
                    return;
                }
            }
        } else {
            body
        };
        if payload.iter().any(|&b| b >= 0x80) {
            *slot = None;
            return;
        }
        let Some(carry) = slot else { return };
        for &byte in payload {
            if carry.len == carry.bytes.len() {
                let status = if carry.started {
                    Sysex7Status::Continue
                } else {
                    Sysex7Status::Start
                };
                send(Some(sysex7(group, status, &carry.bytes)));
                carry.started = true;
                carry.len = 0;
            }
            carry.bytes[carry.len] = byte;
            carry.len += 1;
        }
        if ends {
            let status = if carry.started {
                Sysex7Status::End
            } else {
                Sysex7Status::Complete
            };
            send(Some(sysex7(group, status, &carry.bytes[..carry.len])));
            *slot = None;
        }
    }
}

#[cfg(test)]
mod tests {
    use std::vec::Vec;

    use super::UsbDecoder;
    use crate::Stamped;

    fn feed(decoder: &mut UsbDecoder, packets: &[[u8; 4]]) -> Vec<Stamped> {
        packets.iter().flat_map(|&p| decoder.push(p, 0)).collect()
    }

    #[test]
    fn never_emits_nonconforming() {
        let prefixes: [&[[u8; 4]]; 3] = [
            &[],
            &[[0x04, 0xF0, 0x01, 0x02]],
            &[[0x04, 0xF0, 0x01, 0x02], [0x04, 0x03, 0x04, 0x05]],
        ];
        for prefix in prefixes {
            for cin in 0..16u8 {
                for status in 0..=255u8 {
                    for (d1, d2) in [(0x00, 0x00), (0x7F, 0x7F), (0xF7, 0x00), (0x80, 0xFF)] {
                        let mut decoder = UsbDecoder::new();
                        let mut packets = prefix.to_vec();
                        packets.extend([
                            [cin, status, d1, d2],
                            [0x05, 0xF7, 0, 0],
                            [0x06, 0x01, 0xF7, 0],
                        ]);
                        for s in feed(&mut decoder, &packets) {
                            assert!(
                                s.ump.is_conforming(),
                                "{packets:02X?} gave {:08X?}",
                                s.ump.words
                            );
                        }
                    }
                }
            }
        }
    }

    /// Fix 11. Legacy sent a code index 0x5 packet holding `F6` to its SysEx parser, which swallowed it; this decoder
    /// delivers the tune request.
    #[test]
    fn fix_11_tune_request_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        let out = feed(&mut decoder, &[[0x05, 0xF6, 0, 0]]);
        assert_eq!(
            out.iter().map(|s| s.ump.words[0]).collect::<Vec<_>>(),
            [0x10F6_0000]
        );
    }

    /// Fix 13. Legacy decoded code index 0xF as a voice code index, so `0F 93 00 00` arrived as a song select (`F3`)
    /// and `0F 01 00 00` as an MTC quarter frame (`F1`); this decoder drops both.
    #[test]
    fn fix_13_cin_f_misdecode_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        assert!(feed(&mut decoder, &[[0x0F, 0x93, 0, 0], [0x0F, 0x01, 0, 0]]).is_empty());
    }

    fn words(out: &[Stamped]) -> Vec<[u32; 2]> {
        out.iter()
            .map(|s| [s.ump.words[0], s.ump.words[1]])
            .collect()
    }

    /// Fix 5. Legacy abandoned the rest of a transfer at a voice packet with a high data bit; only that packet is
    /// dropped here, so the note-on after it arrives.
    #[test]
    fn fix_5_bad_packet_alone_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        let out = feed(
            &mut decoder,
            &[[0x09, 0x90, 0xFF, 0x40], [0x09, 0x90, 0x3C, 0x40]],
        );
        assert_eq!(words(&out), [[0x2090_3C40, 0]]);
    }

    /// Decision 9. Legacy read code index 0x3 as "system" and took the kind from the status's low nibble, so
    /// `03 90 3C 40` arrived as a SysEx start (`F0`); a code index 0x2/0x3 packet now needs its matching status.
    #[test]
    fn decision_9_cin_mismatch_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        assert!(
            feed(
                &mut decoder,
                &[[0x03, 0x90, 0x3C, 0x40], [0x02, 0xF2, 0x01, 0x02]]
            )
            .is_empty()
        );
    }

    /// Fix 13. Legacy copied any byte into its SysEx buffer, so `04 F0 01 F7` then `05 F7` delivered `F0 01 F7 F7`;
    /// a SysEx holding a byte of 0x80 or above is dropped whole.
    #[test]
    fn fix_13_high_bit_sysex_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        assert!(
            feed(
                &mut decoder,
                &[[0x04, 0xF0, 0x01, 0xF7], [0x05, 0xF7, 0, 0]]
            )
            .is_empty()
        );
    }

    /// Fix 13. Legacy delivered a SysEx whose end packet's last byte wasn't `F7` (`04 F0 01 02`, `06 03 04` gave
    /// `F0 01 02 03 04`); it is dropped.
    #[test]
    fn fix_13_end_without_f7_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        assert!(
            feed(
                &mut decoder,
                &[[0x04, 0xF0, 0x01, 0x02], [0x06, 0x03, 0x04, 0]]
            )
            .is_empty()
        );
    }

    /// Fix 13. Legacy started a SysEx only at a code index 0x4 `F0`, so `07 F0 03 F7` mid-SysEx was appended to the
    /// old message (`F0 01 02 F0 03 F7`); it starts a new one.
    #[test]
    fn fix_13_short_start_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        let out = feed(
            &mut decoder,
            &[[0x04, 0xF0, 0x01, 0x02], [0x07, 0xF0, 0x03, 0xF7]],
        );
        assert_eq!(words(&out), [[0x3001_0300, 0]]);
    }

    /// Fix 13. Legacy checked every data byte for the high bit, padding included, and abandoned the transfer on one;
    /// only the bytes a message uses are checked, so `0C C1 05 FF` is a program change.
    #[test]
    fn fix_13_padding_legacy_vs_new() {
        let mut decoder = UsbDecoder::new();
        let out = feed(&mut decoder, &[[0x0C, 0xC1, 0x05, 0xFF]]);
        assert_eq!(words(&out), [[0x20C1_0500, 0]]);
    }
}
