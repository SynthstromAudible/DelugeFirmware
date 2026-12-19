//! The device's event stream: frames (`[len u8][site LEB128][Δt LEB128][payload]`), the reserved sites' payloads,
//! device-form site records, and the decoder that turns bytes into events.

use std::collections::BTreeMap;

use crate::Site;
use crate::device_site::{HEADER_SIZE, Header};

pub const HEARTBEAT: u64 = 0;
pub const DROP: u64 = 1;
pub const RUST_LOG: u64 = 2;
pub const PANIC: u64 = 3;
pub const TEXT: u64 = 4;
/// The first record's offset in `.deluge.sites`: ids below it are the reserved sites.
pub const FIRST_RECORD: usize = 16;
/// The cycle counter's rate until a heartbeat gives it: the Deluge's 13.2256 MHz crystal × 30.
pub const DEFAULT_TICK_HZ: u32 = 396_768_750;

/// A LEB128 value at the start of @p bytes, and its length.
pub fn read_leb(bytes: &[u8]) -> Option<(u64, usize)> {
    let mut v = 0u64;
    for (i, b) in bytes.iter().enumerate().take(10) {
        v |= u64::from(b & 0x7f) << (7 * i);
        if b & 0x80 == 0 {
            return Some((v, i + 1));
        }
    }
    None
}

/// A device-form call-site record.
#[derive(Clone, Debug, PartialEq)]
pub struct DeviceSite {
    /// The call site's address, for symbolizing.
    pub at: u32,
    pub kind: u8,
    pub level: u8,
    pub arg_types: Vec<u8>,
    pub channel: String,
    pub format: String,
}

impl DeviceSite {
    /// The record as the renderer reads it.
    pub fn site(&self) -> Site<'_> {
        Site {
            kind: self.kind,
            level: self.level,
            channel: &self.channel,
            format: &self.format,
            arg_types: &self.arg_types,
        }
    }
}

/// Every record in a `.deluge.sites` section's bytes, by site id (its offset).
pub fn device_sites(section: &[u8]) -> BTreeMap<u64, DeviceSite> {
    let mut sites = BTreeMap::new();
    let mut at = FIRST_RECORD;
    while let Some(h) = section.get(at..).and_then(Header::read) {
        let (n, cl, fl) = (
            usize::from(h.arg_count),
            usize::from(h.channel_len),
            usize::from(h.format_len),
        );
        let Some(body) = section.get(at + HEADER_SIZE..at + HEADER_SIZE + n + cl + fl) else {
            break;
        };
        sites.insert(
            at as u64,
            DeviceSite {
                at: h.at,
                kind: h.kind,
                level: h.level,
                arg_types: body[..n].to_vec(),
                channel: String::from_utf8_lossy(&body[n..n + cl]).into_owned(),
                format: String::from_utf8_lossy(&body[n + cl..]).into_owned(),
            },
        );
        at = (at + HEADER_SIZE + body.len() + 3) & !3;
    }
    sites
}

/// One decoded frame. `ticks` is the stream's 64-bit tick count at the frame.
#[derive(Clone, Debug, PartialEq)]
pub enum Event {
    /// A call site's frame: its record's id and argument bytes.
    Log {
        ticks: u64,
        id: u64,
        args: Vec<u8>,
    },
    /// One whole line of text frames, without its line ending.
    Text {
        ticks: u64,
        line: String,
    },
    /// A Rust `log` call.
    RustLog {
        ticks: u64,
        level: u8,
        target: String,
        file: u32,
        file_len: u16,
        line: u32,
        message: String,
    },
    Panic {
        ticks: u64,
        message: String,
    },
    /// Frames the device dropped just before this point.
    Drop {
        ticks: u64,
        count: u32,
    },
    Heartbeat {
        ticks: u64,
        build_id: Vec<u8>,
        tick_hz: u32,
        drops: u32,
    },
    /// A reserved id this decoder does not know.
    Unknown {
        ticks: u64,
        id: u64,
    },
}

/// Turns stream bytes, fed in any pieces, into events.
pub struct Decoder {
    pending: Vec<u8>,
    ticks: u64,
    text: Vec<u8>,
    /// The tick rate: DEFAULT_TICK_HZ until a heartbeat gives it.
    pub tick_hz: u32,
}

impl Default for Decoder {
    fn default() -> Self {
        Self::new()
    }
}

fn take_str(bytes: &[u8]) -> Option<(String, &[u8])> {
    let n = usize::from(*bytes.first()?);
    let s = bytes.get(1..1 + n)?;
    Some((String::from_utf8_lossy(s).into_owned(), &bytes[1 + n..]))
}

fn take_u32(bytes: &[u8]) -> Option<(u32, &[u8])> {
    Some((
        u32::from_le_bytes(bytes.get(..4)?.try_into().ok()?),
        &bytes[4..],
    ))
}

impl Decoder {
    pub fn new() -> Self {
        Self {
            pending: Vec::new(),
            ticks: 0,
            text: Vec::new(),
            tick_hz: DEFAULT_TICK_HZ,
        }
    }

    /// The events whose frames complete with @p bytes.
    pub fn feed(&mut self, bytes: &[u8]) -> Vec<Event> {
        self.pending.extend_from_slice(bytes);
        let mut events = Vec::new();
        let mut at = 0;
        while let Some(&len) = self.pending.get(at) {
            let end = at + 1 + usize::from(len);
            if end > self.pending.len() {
                break;
            }
            let frame = self.pending[at + 1..end].to_vec();
            at = end;
            self.frame(&frame, &mut events);
        }
        self.pending.drain(..at);
        events
    }

    /// @p ticks in seconds, at the tick rate.
    pub fn seconds(&self, ticks: u64) -> f64 {
        ticks as f64 / f64::from(self.tick_hz)
    }

    fn frame(&mut self, frame: &[u8], events: &mut Vec<Event>) {
        let Some((id, a)) = read_leb(frame) else {
            return;
        };
        let Some((delta, b)) = read_leb(&frame[a..]) else {
            return;
        };
        self.ticks += delta;
        let ticks = self.ticks;
        let payload = &frame[a + b..];
        match id {
            HEARTBEAT => {
                if let Some(e) = self.heartbeat(payload) {
                    events.push(e);
                }
            }
            DROP => {
                if let Some((count, _)) = take_u32(payload) {
                    // A dropped text frame may have broken the line in progress.
                    self.text.clear();
                    events.push(Event::Drop { ticks, count });
                }
            }
            RUST_LOG => {
                if let Some(e) = rust_log(ticks, payload) {
                    events.push(e);
                }
            }
            PANIC => {
                if let Some((message, _)) = take_str(payload) {
                    events.push(Event::Panic { ticks, message });
                }
            }
            TEXT => {
                let Some(n) = payload.first().map(|&n| usize::from(n)) else {
                    return;
                };
                self.text
                    .extend_from_slice(payload.get(1..1 + n).unwrap_or(&[]));
                while let Some(nl) = self.text.iter().position(|&c| c == b'\n') {
                    let mut line: Vec<u8> = self.text.drain(..=nl).collect();
                    line.pop();
                    if line.last() == Some(&b'\r') {
                        line.pop();
                    }
                    events.push(Event::Text {
                        ticks,
                        line: String::from_utf8_lossy(&line).into_owned(),
                    });
                }
            }
            id if id >= FIRST_RECORD as u64 => events.push(Event::Log {
                ticks,
                id,
                args: payload.to_vec(),
            }),
            id => events.push(Event::Unknown { ticks, id }),
        }
    }

    fn heartbeat(&mut self, payload: &[u8]) -> Option<Event> {
        let (&version, rest) = payload.split_first()?;
        if version != 1 {
            return None;
        }
        let (&id_len, rest) = rest.split_first()?;
        let build_id = rest.get(..usize::from(id_len))?.to_vec();
        let rest = &rest[usize::from(id_len)..];
        let (tick_hz, rest) = take_u32(rest)?;
        let ticks = u64::from_le_bytes(rest.get(..8)?.try_into().ok()?);
        let (drops, _) = take_u32(&rest[8..])?;
        // The device's own count re-anchors the clock: a late reader's time starts right.
        self.ticks = ticks;
        if tick_hz != 0 {
            self.tick_hz = tick_hz;
        }
        Some(Event::Heartbeat {
            ticks,
            build_id,
            tick_hz,
            drops,
        })
    }
}

fn rust_log(ticks: u64, payload: &[u8]) -> Option<Event> {
    let (&level, rest) = payload.split_first()?;
    let (target, rest) = take_str(rest)?;
    let (file, rest) = take_u32(rest)?;
    let file_len = u16::from_le_bytes(rest.get(..2)?.try_into().ok()?);
    let (line, rest) = take_u32(&rest[2..])?;
    let (message, _) = take_str(rest)?;
    Some(Event::RustLog {
        ticks,
        level,
        target,
        file,
        file_len,
        line,
        message,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn frame(site: u8, delta: u8, payload: &[u8]) -> Vec<u8> {
        let mut f = vec![(2 + payload.len()) as u8, site, delta];
        f.extend_from_slice(payload);
        f
    }

    #[test]
    fn leb_values_read_with_their_length() {
        assert_eq!(read_leb(&[0xac, 0x02, 9]), Some((300, 2)));
        assert_eq!(read_leb(&[0x80; 11]), None);
    }

    #[test]
    fn frames_split_across_feeds_decode_once_whole() {
        let mut d = Decoder::new();
        let bytes = frame(4, 10, &[3, b'h', b'i', b'\n']);
        assert!(d.feed(&bytes[..3]).is_empty());
        assert_eq!(
            d.feed(&bytes[3..]),
            vec![Event::Text {
                ticks: 10,
                line: "hi".into()
            }]
        );
    }

    #[test]
    fn text_lines_span_frames_and_a_drop_discards_the_partial_one() {
        let mut d = Decoder::new();
        let mut bytes = frame(4, 1, &[3, b'a', b'b', b'c']);
        bytes.extend(frame(4, 1, &[4, b'd', b'\r', b'\n', b'e']));
        bytes.extend(frame(1, 1, &[2, 0, 0, 0]));
        bytes.extend(frame(4, 1, &[2, b'f', b'\n']));
        assert_eq!(
            d.feed(&bytes),
            vec![
                Event::Text {
                    ticks: 2,
                    line: "abcd".into()
                },
                Event::Drop { ticks: 3, count: 2 },
                Event::Text {
                    ticks: 4,
                    line: "f".into()
                },
            ]
        );
    }

    #[test]
    fn a_heartbeat_re_anchors_the_clock_and_sets_the_rate() {
        let mut d = Decoder::new();
        let mut payload = vec![1, 2, 0xab, 0xcd];
        payload.extend_from_slice(&1000u32.to_le_bytes());
        payload.extend_from_slice(&5000u64.to_le_bytes());
        payload.extend_from_slice(&7u32.to_le_bytes());
        let mut bytes = frame(0, 9, &payload);
        bytes.extend(frame(20, 100, &[1]));
        assert_eq!(
            d.feed(&bytes),
            vec![
                Event::Heartbeat {
                    ticks: 5000,
                    build_id: vec![0xab, 0xcd],
                    tick_hz: 1000,
                    drops: 7
                },
                Event::Log {
                    ticks: 5100,
                    id: 20,
                    args: vec![1]
                },
            ]
        );
        assert_eq!(d.seconds(5100), 5.1);
    }

    #[test]
    fn rust_log_and_panic_payloads_decode() {
        let mut d = Decoder::new();
        let mut p = vec![2, 2, b's', b'd'];
        p.extend_from_slice(&[0x10, 0, 0, 0, 3, 0, 7, 0, 0, 0, 2, b'o', b'k']);
        let mut bytes = frame(2, 0, &p);
        bytes.extend(frame(3, 0, &[4, b'b', b'o', b'o', b'm']));
        assert_eq!(
            d.feed(&bytes),
            vec![
                Event::RustLog {
                    ticks: 0,
                    level: 2,
                    target: "sd".into(),
                    file: 0x10,
                    file_len: 3,
                    line: 7,
                    message: "ok".into()
                },
                Event::Panic {
                    ticks: 0,
                    message: "boom".into()
                },
            ]
        );
    }

    #[test]
    fn device_records_read_from_offset_16_at_4_byte_steps() {
        let mut section = vec![0u8; 16];
        for (at, channel, format, types) in [
            (0x100u32, "audio", "n={}", &[3u8][..]),
            (0x200, "ui", "hi", &[][..]),
        ] {
            section.extend_from_slice(&at.to_le_bytes());
            section.extend_from_slice(&[1, 2, types.len() as u8, channel.len() as u8]);
            section.extend_from_slice(&(format.len() as u16).to_le_bytes());
            section.extend_from_slice(&[0, 0]);
            section.extend_from_slice(types);
            section.extend_from_slice(channel.as_bytes());
            section.extend_from_slice(format.as_bytes());
            while section.len() % 4 != 0 {
                section.push(0);
            }
        }
        let sites = device_sites(&section);
        assert_eq!(sites.len(), 2);
        assert_eq!(sites[&16].channel, "audio");
        assert_eq!(sites[&16].arg_types, vec![3]);
        assert_eq!(sites[&16].format, "n={}");
        assert_eq!(sites[&40].at, 0x200);
        assert_eq!(sites[&40].format, "hi");
    }
}
