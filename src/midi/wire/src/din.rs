//! MIDI 1.0 DIN bytes to stamped UMP packets.

use crate::ump::{
    Stamped, Sysex7Status, Ump, bytes_per_status, is_defined_system, message_to_ump, sysex7,
};

/// The packets a DIN byte stream carries, decoded one byte at a time (MIDI 1.0, with UMP's rules for what goes out).
///
/// - A real-time byte goes out at once, even inside a message or a SysEx, and disturbs neither.
/// - Voice statuses keep running status. `F0`, `F7` and every system-common status cancel it, and any status but a
///   real-time byte drops a half-received message.
/// - A SysEx goes out as type 0x3 chunks of up to 6 bytes, without `F0`/`F7`. A chunk goes out when the byte after it
///   shows whether more follow, stamped with that byte. A status inside a SysEx ends it unclosed: no End goes out.
/// - The undefined `F4`, `F5`, `F9` and `FD` are dropped, and a data byte with no status is dropped.
///
/// Everything goes out on group 0.
#[derive(Clone, Copy, Debug, Default)]
pub struct DinDecoder {
    /// The status of the message being received; a voice status stays here as running status.
    status: Option<u8>,
    /// The data bytes received for it.
    data: [u8; 2],
    /// How many of `data` are received.
    received: usize,
    /// The SysEx being received, if any.
    sysex: Option<SysexChunk>,
}

/// The bytes of a SysEx not yet sent.
#[derive(Clone, Copy, Debug, Default)]
struct SysexChunk {
    bytes: [u8; 6],
    len: usize,
    /// Whether a Start has gone out for this message.
    started: bool,
}

impl DinDecoder {
    /// A decoder with nothing received.
    #[must_use]
    pub const fn new() -> Self {
        Self {
            status: None,
            data: [0; 2],
            received: 0,
            sysex: None,
        }
    }

    /// Takes the next byte, which arrived at `stamp`.
    ///
    /// Returns the packet it completes, if any, stamped with `stamp`.
    pub fn push(&mut self, byte: u8, stamp: u32) -> Option<Stamped> {
        let ump = match byte {
            0xF8..=0xFF => message_to_ump(byte, 0, 0, 0),
            0xF0 => {
                self.status = None;
                self.sysex = Some(SysexChunk::default());
                None
            }
            0xF7 => {
                self.status = None;
                self.sysex.take().map(|chunk| {
                    let status = if chunk.started {
                        Sysex7Status::End
                    } else {
                        Sysex7Status::Complete
                    };
                    sysex7(0, status, &chunk.bytes[..chunk.len])
                })
            }
            0x80..=0xF6 => {
                self.sysex = None;
                self.received = 0;
                self.status = None;
                if is_defined_system(byte) && bytes_per_status(byte) == 1 {
                    message_to_ump(byte, 0, 0, 0)
                } else if byte < 0xF0 || is_defined_system(byte) {
                    self.status = Some(byte);
                    None
                } else {
                    None // F4, F5: undefined
                }
            }
            _ => self.data_byte(byte),
        };
        ump.map(|ump| Stamped { stamp, ump })
    }

    fn data_byte(&mut self, byte: u8) -> Option<Ump> {
        if let Some(chunk) = &mut self.sysex {
            let mut full = None;
            if chunk.len == chunk.bytes.len() {
                let status = if chunk.started {
                    Sysex7Status::Continue
                } else {
                    Sysex7Status::Start
                };
                full = Some(sysex7(0, status, &chunk.bytes));
                chunk.started = true;
                chunk.len = 0;
            }
            chunk.bytes[chunk.len] = byte;
            chunk.len += 1;
            return full;
        }
        let status = self.status?;
        self.data[self.received] = byte;
        self.received += 1;
        if self.received + 1 < bytes_per_status(status) {
            return None;
        }
        self.received = 0;
        if status >= 0xF0 {
            self.status = None; // system common messages keep no running status
        }
        message_to_ump(status, self.data[0], self.data[1], 0)
    }
}

#[cfg(test)]
mod tests {
    use std::vec::Vec;

    use super::DinDecoder;
    use crate::{Stamped, Ump};

    fn feed(decoder: &mut DinDecoder, bytes: &[u8]) -> Vec<Stamped> {
        bytes.iter().filter_map(|&b| decoder.push(b, 0)).collect()
    }

    #[test]
    fn stamps_pass_through_unchanged() {
        let mut decoder = DinDecoder::new();
        assert_eq!(decoder.push(0x90, 0xFFFF_FFFE), None);
        assert_eq!(decoder.push(0x3C, 0xFFFF_FFFF), None);
        assert_eq!(
            decoder.push(0x40, 0),
            Some(Stamped {
                stamp: 0,
                ump: Ump {
                    words: [0x2090_3C40, 0, 0, 0]
                }
            })
        );
        assert_eq!(
            decoder.push(0xF8, 0xFFFF_FFFF).map(|s| s.stamp),
            Some(0xFFFF_FFFF)
        );
    }

    #[test]
    fn never_emits_nonconforming() {
        let prefixes: [&[u8]; 6] = [
            &[],
            &[0x90],
            &[0x90, 0x3C],
            &[0x90, 0x3C, 0x40],
            &[0xF0, 0x01, 0x02, 0x03, 0x04, 0x05],
            &[0xF0, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06],
        ];
        for prefix in prefixes {
            for next in 0..=255u8 {
                for tail in [0x00u8, 0x7F, 0xF7] {
                    let mut decoder = DinDecoder::new();
                    let mut bytes = prefix.to_vec();
                    bytes.extend([next, tail, tail]);
                    for s in feed(&mut decoder, &bytes) {
                        assert!(
                            s.ump.is_conforming(),
                            "{bytes:02X?} gave {:08X?}",
                            s.ump.words
                        );
                    }
                }
            }
        }
    }

    /// Fix 10. Legacy kept running status across `F0`…`F7`, so `90 3C 40 F0 01 F7 3E 40` gave a second note-on (3E
    /// 40) after the SysEx. MIDI 1.0 cancels running status at `F0`, and so does this decoder.
    #[test]
    fn fix_10_running_status_after_sysex_legacy_vs_new() {
        let mut decoder = DinDecoder::new();
        let out = feed(
            &mut decoder,
            &[0x90, 0x3C, 0x40, 0xF0, 0x01, 0xF7, 0x3E, 0x40],
        );
        let notes: Vec<u32> = out
            .iter()
            .map(|s| s.ump.words[0])
            .filter(|w| w >> 28 == 0x2)
            .collect();
        assert_eq!(notes, [0x2090_3C40]);
    }

    fn words(out: &[Stamped]) -> Vec<u32> {
        out.iter().map(|s| s.ump.words[0]).collect()
    }

    /// Fix 12. Legacy kept the last message's bytes in a short message's unused data bytes, so `90 3C 40 F3 02` gave a
    /// song select carrying a stale 0x40 (`F3 02 40`), and thru forwarded it. UMP writes them as 0.
    #[test]
    fn fix_12_unused_bytes_legacy_vs_new() {
        let mut decoder = DinDecoder::new();
        let out = feed(&mut decoder, &[0x90, 0x3C, 0x40, 0xF3, 0x02]);
        assert_eq!(words(&out), [0x2090_3C40, 0x10F3_0200]);
    }

    /// Decision 9. Legacy delivered the undefined `F4`, `F5`, `F9` and `FD` as messages; this decoder drops them, and
    /// `F9`/`FD` still disturb nothing in progress.
    #[test]
    fn decision_9_undefined_bytes_legacy_vs_new() {
        let mut decoder = DinDecoder::new();
        assert!(feed(&mut decoder, &[0xF4, 0xF5, 0xF9, 0xFD]).is_empty());
        let out = feed(&mut decoder, &[0x90, 0xF9, 0x3C, 0xFD, 0x40]);
        assert_eq!(words(&out), [0x2090_3C40]);
    }
}
