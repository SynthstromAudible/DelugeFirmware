//! Universal MIDI Packets and the MIDI 1.0 content this crate puts in them: system messages (type 0x1), MIDI 1.0
//! channel voice messages (type 0x2) and 7-bit SysEx (type 0x3). The layout is the UMP specification's, bit for bit,
//! and mirrors the C++ `deluge::midi::Ump` (`src/midi/ump.h`); `tests/fixtures/midi/ump_vectors.txt` holds both to it.

use crate::fixed::FixedVec;

/// Message types, the top four bits of a packet's first word.
pub mod kind {
    /// System common and real-time messages.
    pub const SYSTEM: u8 = 0x1;
    /// MIDI 1.0 channel voice messages.
    pub const MIDI1_VOICE: u8 = 0x2;
    /// 64-bit data messages: 7-bit SysEx.
    pub const DATA64: u8 = 0x3;
}

/// A Universal MIDI Packet: one to four 32-bit words, the first carrying the type and the group.
///
/// Laid out as its four words, so a C `uint32_t words[4]` packet can be read as one in place.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
#[repr(transparent)]
pub struct Ump {
    /// The words; those past [`Ump::size`] are 0.
    pub words: [u32; 4],
}

impl Ump {
    /// The message type, bits 31–28 of the first word.
    #[must_use]
    pub const fn kind(&self) -> u8 {
        (self.words[0] >> 28) as u8
    }

    /// The group, bits 27–24 of the first word.
    #[must_use]
    pub const fn group(&self) -> u8 {
        ((self.words[0] >> 24) & 0x0F) as u8
    }

    /// How many words the packet takes, by its type.
    #[must_use]
    pub const fn size(&self) -> usize {
        const WORDS: [usize; 16] = [1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4];
        WORDS[(self.words[0] >> 28) as usize]
    }

    /// Whether the packet conforms to the UMP specification as this crate emits it: a defined system message, a MIDI
    /// 1.0 voice message or a 7-bit SysEx packet, its data 7-bit, every unused byte and word 0.
    #[must_use]
    pub fn is_conforming(&self) -> bool {
        let [w0, w1, w2, w3] = self.words;
        match self.kind() {
            kind::SYSTEM | kind::MIDI1_VOICE => {
                let status = (w0 >> 16) as u8;
                let defined = if self.kind() == kind::SYSTEM {
                    is_defined_system(status)
                } else {
                    (0x80..0xF0).contains(&status)
                };
                let unused = match bytes_per_status(status) {
                    1 => 0xFFFF,
                    2 => 0x00FF,
                    _ => 0x0000,
                };
                defined && w0 & unused == 0 && w0 & 0x8080 == 0 && w1 | w2 | w3 == 0
            }
            kind::DATA64 => {
                let status = (w0 >> 20) & 0x0F;
                let count = ((w0 >> 16) & 0x0F) as usize;
                if status > 3 || count > 6 || w2 | w3 != 0 {
                    return false;
                }
                let bytes = [
                    (w0 >> 8) as u8,
                    w0 as u8,
                    (w1 >> 24) as u8,
                    (w1 >> 16) as u8,
                    (w1 >> 8) as u8,
                    w1 as u8,
                ];
                bytes
                    .iter()
                    .enumerate()
                    .all(|(i, &b)| if i < count { b < 0x80 } else { b == 0 })
            }
            _ => false,
        }
    }
}

/// A packet and the arrival stamp of the input that completed it: the wrapping 32-bit count the board code gives
/// each byte or transfer, passed through unchanged.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub struct Stamped {
    /// When the input that completed the packet arrived.
    pub stamp: u32,
    /// The packet.
    pub ump: Ump,
}

/// Where a 7-bit SysEx packet falls in its message.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Sysex7Status {
    /// The whole message, in one packet.
    Complete = 0,
    /// The first packet of several.
    Start = 1,
    /// A middle packet.
    Continue = 2,
    /// The last packet of several.
    End = 3,
}

/// A 7-bit SysEx packet (type 0x3) holding `bytes`, which are the message's body without `F0`/`F7`.
///
/// `bytes` holds at most 6, each 7-bit: the codecs never pass more, and the extra bytes are left out if they do.
#[must_use]
pub fn sysex7(group: u8, status: Sysex7Status, bytes: &[u8]) -> Ump {
    let count = bytes.len().min(6);
    let mut b = [0u8; 6];
    for (slot, &byte) in b.iter_mut().zip(&bytes[..count]) {
        *slot = byte & 0x7F;
    }
    let w0 = (u32::from(kind::DATA64) << 28)
        | (u32::from(group & 0x0F) << 24)
        | ((status as u32) << 20)
        | ((count as u32) << 16)
        | (u32::from(b[0]) << 8)
        | u32::from(b[1]);
    let w1 = u32::from_be_bytes([b[2], b[3], b[4], b[5]]);
    Ump {
        words: [w0, w1, 0, 0],
    }
}

/// The status and body bytes of a 7-bit SysEx packet; none for any other packet, or a status or count the
/// specification does not define.
#[must_use]
pub fn sysex7_bytes(ump: &Ump) -> Option<(Sysex7Status, FixedVec<u8, 6>)> {
    if ump.kind() != kind::DATA64 {
        return None;
    }
    let [w0, w1, ..] = ump.words;
    let status = match (w0 >> 20) & 0x0F {
        0 => Sysex7Status::Complete,
        1 => Sysex7Status::Start,
        2 => Sysex7Status::Continue,
        3 => Sysex7Status::End,
        _ => return None,
    };
    let count = ((w0 >> 16) & 0x0F) as usize;
    if count > 6 {
        return None;
    }
    let all = [
        (w0 >> 8) as u8,
        w0 as u8,
        (w1 >> 24) as u8,
        (w1 >> 16) as u8,
        (w1 >> 8) as u8,
        w1 as u8,
    ];
    let mut bytes = FixedVec::new();
    for &b in &all[..count] {
        bytes.push(b);
    }
    Some((status, bytes))
}

/// How many bytes a message takes on the wire, its status byte included, as the C++ `bytes_per_status`: 1, 2 or 3.
#[must_use]
pub const fn bytes_per_status(status: u8) -> usize {
    match status {
        0xF0 | 0xF4..=0xFF => 1,
        0xF1 | 0xF3 => 2,
        _ if status >> 4 == 0x0C || status >> 4 == 0x0D => 2,
        _ => 3,
    }
}

/// Whether `status` is a system message a type 0x1 packet carries: `F1`, `F2`, `F3`, `F6` and the defined real-time
/// bytes.
#[must_use]
pub const fn is_defined_system(status: u8) -> bool {
    matches!(
        status,
        0xF1 | 0xF2 | 0xF3 | 0xF6 | 0xF8 | 0xFA | 0xFB | 0xFC | 0xFE | 0xFF
    )
}

/// The packet a MIDI 1.0 message goes in, as the C++ `to_ump`: type 0x2 for a voice status, type 0x1 for a system
/// one. The data bytes are masked to 7 bits and those the status does not take are 0.
///
/// None for a data byte as `status`, a SysEx start or end, or an undefined system byte.
#[must_use]
pub fn message_to_ump(status: u8, data1: u8, data2: u8, group: u8) -> Option<Ump> {
    let kind = match status {
        0x80..=0xEF => kind::MIDI1_VOICE,
        s if is_defined_system(s) => kind::SYSTEM,
        _ => return None,
    };
    let bytes = bytes_per_status(status);
    let data1 = if bytes >= 2 {
        u32::from(data1 & 0x7F)
    } else {
        0
    };
    let data2 = if bytes >= 3 {
        u32::from(data2 & 0x7F)
    } else {
        0
    };
    Some(Ump {
        words: [
            (u32::from(kind) << 28)
                | (u32::from(group & 0x0F) << 24)
                | (u32::from(status) << 16)
                | (data1 << 8)
                | data2,
            0,
            0,
            0,
        ],
    })
}

/// The MIDI 1.0 message a packet carries, as `(status, data1, data2)`, as the C++ `from_ump`: the unused data bytes
/// read as 0. None for a packet of another type, a status its type does not carry, or a data byte with the high bit
/// set.
#[must_use]
pub fn ump_to_message(ump: &Ump) -> Option<(u8, u8, u8)> {
    let w0 = ump.words[0];
    let (status, data1, data2) = ((w0 >> 16) as u8, (w0 >> 8) as u8, w0 as u8);
    if (data1 | data2) & 0x80 != 0 {
        return None;
    }
    let carried = match ump.kind() {
        kind::MIDI1_VOICE => (0x80..0xF0).contains(&status),
        kind::SYSTEM => is_defined_system(status),
        _ => false,
    };
    if !carried {
        return None;
    }
    let bytes = bytes_per_status(status);
    Some((
        status,
        if bytes >= 2 { data1 } else { 0 },
        if bytes >= 3 { data2 } else { 0 },
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sysex7_round_trips_every_status_and_length() {
        let body = [0x01, 0x02, 0x03, 0x04, 0x05, 0x06];
        for status in [
            Sysex7Status::Complete,
            Sysex7Status::Start,
            Sysex7Status::Continue,
            Sysex7Status::End,
        ] {
            for len in 0..=6 {
                let ump = sysex7(0x5, status, &body[..len]);
                assert!(ump.is_conforming(), "{ump:08X?}");
                assert_eq!(ump.group(), 5);
                let (got_status, bytes) = sysex7_bytes(&ump).expect("a SysEx7 packet");
                assert_eq!(got_status, status);
                assert_eq!(bytes.as_slice(), &body[..len]);
            }
        }
    }

    #[test]
    fn sysex7_packs_the_specification_layout() {
        let ump = sysex7(
            2,
            Sysex7Status::Start,
            &[0x7E, 0x7F, 0x06, 0x01, 0x00, 0x21],
        );
        assert_eq!(ump.words, [0x3216_7E7F, 0x0601_0021, 0, 0]);
    }

    #[test]
    fn is_conforming_rejects_what_the_specification_does_not_allow() {
        for word in [
            0x10F4_0000u32, // undefined system byte
            0x10F8_0100,    // a real-time byte with a data byte
            0x20C1_0501,    // a 2-byte message's unused byte set
            0x2090_8040,    // a data byte with the high bit set
            0x2070_0000,    // a data byte as a voice status
            0x40903C00,     // a MIDI 2.0 packet
            0x3047_0000,    // a SysEx7 status past End
            0x3007_0000,    // a SysEx7 count past 6
            0x3001_0001,    // a SysEx7 byte past its count
        ] {
            assert!(
                !Ump {
                    words: [word, 0, 0, 0]
                }
                .is_conforming(),
                "{word:08X}"
            );
        }
        assert!(
            !Ump {
                words: [0x10F8_0000, 1, 0, 0]
            }
            .is_conforming()
        );
        assert!(
            Ump {
                words: [0x2390_3C64, 0, 0, 0]
            }
            .is_conforming()
        );
    }
}
