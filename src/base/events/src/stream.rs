//! The device's event stream: frames (`[len u8][site LEB128][Δt LEB128][payload]`), the reserved sites' payloads,
//! device-form site records, and the decoder that turns bytes into events.

use std::collections::BTreeMap;

use crate::Site;
use crate::device_site::{HAS_LOCATION, HEADER_SIZE, Header};

pub const HEARTBEAT: u64 = 0;
pub const DROP: u64 = 1;
pub const RUST_LOG: u64 = 2;
pub const PANIC: u64 = 3;
pub const TEXT: u64 = 4;
pub const BACKTRACE: u64 = 5;
/// An inline site record, for a stream read with no ELF (the simulator's): `[id LEB128][kind u8][level u8]
/// [arg_count u8][arg types…][channel_len u8][channel…][format_len u16 LE][format…]`. Once a stream has carried one,
/// a frame's site id is valid when a record declared it.
pub const RECORD: u64 = 6;
/// An interrupt context's name: `[slot u8][irq u16 LE]`, the context id spans inside that GIC interrupt's handler
/// carry. Written for each slot when the stream starts and on each registration after.
pub const IRQ_SLOT: u64 = 7;
/// What an Embassy executor did with a task, at the trace floor: `[what u8][executor u32 LE][task u32 LE]`, both the
/// addresses the executor names them by (task 0 for an executor's idle). `what` is a [`TaskEvent`].
pub const TASK: u64 = 8;
/// The last reserved site this decoder knows: a frame naming a later one below FIRST_RECORD is out of step.
const LAST_RESERVED: u64 = TASK;

/// What a `TASK` frame says happened.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TaskEvent {
    /// The task was spawned.
    New,
    /// It was woken: it waits to be polled.
    Ready,
    /// A poll of it begins.
    Begin,
    /// That poll has returned.
    End,
    /// It finished and was freed.
    Gone,
    /// The executor has run every task it had ready.
    Idle,
}

impl TaskEvent {
    /// The event a `TASK` frame's first byte names.
    #[must_use]
    pub fn from_code(code: u8) -> Option<Self> {
        Some(match code {
            0 => Self::New,
            1 => Self::Ready,
            2 => Self::Begin,
            3 => Self::End,
            4 => Self::Gone,
            5 => Self::Idle,
            _ => return None,
        })
    }

    /// Its name in text and JSON.
    #[must_use]
    pub fn name(self) -> &'static str {
        match self {
            Self::New => "new",
            Self::Ready => "ready",
            Self::Begin => "begin",
            Self::End => "end",
            Self::Gone => "gone",
            Self::Idle => "idle",
        }
    }
}
/// A backtrace's flags: its PCs are a stack scan's guesses, not an unwind's frames.
pub const BACKTRACE_SCANNED: u8 = 1;
/// A backtrace's flags: the stack held more frames than the frame carries.
pub const BACKTRACE_TRUNCATED: u8 = 2;
/// The first record's offset in `.deluge.sites`: ids below it are the reserved sites (those after IRQ_SLOT unused).
pub const FIRST_RECORD: usize = 16;
/// The stream clock's rate until a heartbeat gives it: the device's embassy-time clock, in microseconds.
pub const DEFAULT_TICK_HZ: u32 = 1_000_000;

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
    /// The call site's file and line, when the record carries them (Rust's records do); otherwise the decoder
    /// symbolizes `at`.
    pub location: Option<(String, u32)>,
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
        let mut end = at + HEADER_SIZE + body.len();
        let mut location = None;
        if h.flags & HAS_LOCATION != 0 {
            let Some((file, line, tail_end)) = location_tail(section, end) else {
                break;
            };
            location = Some((file, line));
            end = tail_end;
        }
        sites.insert(
            at as u64,
            DeviceSite {
                at: h.at,
                kind: h.kind,
                level: h.level,
                arg_types: body[..n].to_vec(),
                channel: String::from_utf8_lossy(&body[n..n + cl]).into_owned(),
                format: String::from_utf8_lossy(&body[n + cl..]).into_owned(),
                location,
            },
        );
        at = (end + 3) & !3;
    }
    sites
}

/// A device record's location tail from @p at (just past its format): the file, the line and where the tail ends.
fn location_tail(section: &[u8], at: usize) -> Option<(String, u32, usize)> {
    let at = (at + 1) & !1;
    let file_len = usize::from(u16::from_le_bytes(
        section.get(at..at + 2)?.try_into().ok()?,
    ));
    let file = section.get(at + 2..at + 2 + file_len)?;
    let line_at = (at + 2 + file_len + 3) & !3;
    let line = u32::from_le_bytes(section.get(line_at..line_at + 4)?.try_into().ok()?);
    Some((
        String::from_utf8_lossy(file).into_owned(),
        line,
        line_at + 4,
    ))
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
    /// The call chain of the violation, panic or fault before it: return addresses, innermost first.
    Backtrace {
        ticks: u64,
        /// A stack scan's probable frames, not an unwind's.
        scanned: bool,
        /// The stack held more frames than these.
        truncated: bool,
        pcs: Vec<u32>,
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
    /// A site record the stream carries itself: the frames after it may name @p id.
    Record {
        ticks: u64,
        id: u64,
        site: DeviceSite,
    },
    /// Executor @p executor did @p what with task @p task.
    Task {
        ticks: u64,
        executor: u32,
        task: u32,
        what: TaskEvent,
    },
    /// Context @p slot is GIC interrupt @p irq: spans inside its handler carry it.
    IrqSlot {
        ticks: u64,
        slot: u8,
        irq: u16,
    },
    /// The stream was out of step (bytes lost or garbled): @p bytes were passed over to find the next whole frame.
    Resync {
        ticks: u64,
        bytes: u64,
    },
}

/// Turns stream bytes, fed in any pieces, into events.
pub struct Decoder {
    pending: Vec<u8>,
    ticks: u64,
    text: Vec<u8>,
    /// The text up to the next line end is the tail of a line that lost a piece, and is not shown.
    broken_line: bool,
    /// Bytes passed over since the stream was last in step.
    skipped: u64,
    /// The image's record ids, once known: a frame naming another is out of step.
    records: Option<std::collections::BTreeSet<u64>>,
    /// The ids the stream's own records declared, once it has carried one: a frame naming another is out of step.
    inline: Option<std::collections::BTreeSet<u64>>,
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
            broken_line: false,
            skipped: 0,
            records: None,
            inline: None,
            tick_hz: DEFAULT_TICK_HZ,
        }
    }

    /// The image's record ids (its `.deluge.sites` keys): from now on a frame naming another is out of step.
    pub fn set_records(&mut self, ids: impl IntoIterator<Item = u64>) {
        self.records = Some(ids.into_iter().collect());
    }

    /// The events whose frames complete with @p bytes.
    ///
    /// A frame carries no marker, so a lost or garbled byte puts the reader out of step: its length byte is wrong and
    /// what it frames is malformed. Such a frame is passed over a byte at a time until one reads whole, and the bytes
    /// passed over are reported in a resync event. A garbled frame that happens to read whole is taken as it reads.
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
            let Some(found) = self.frame(&frame) else {
                if self.skipped == 0 {
                    // The line in progress lost its next piece.
                    self.break_line();
                }
                self.skipped += 1;
                at += 1;
                continue;
            };
            if self.skipped > 0 {
                events.push(Event::Resync {
                    ticks: self.ticks,
                    bytes: self.skipped,
                });
                self.skipped = 0;
            }
            events.extend(found);
            at = end;
        }
        self.pending.drain(..at);
        events
    }

    /// @p ticks in seconds, at the tick rate.
    pub fn seconds(&self, ticks: u64) -> f64 {
        ticks as f64 / f64::from(self.tick_hz)
    }

    /// The text in progress lost a piece: it, and what follows up to the next line end, are not a whole line.
    fn break_line(&mut self) {
        self.text.clear();
        self.broken_line = true;
    }

    /// The events of one frame (`[site][Δt][payload]`); None, the decoder unchanged, when it is malformed.
    fn frame(&mut self, frame: &[u8]) -> Option<Vec<Event>> {
        let (id, a) = read_leb(frame)?;
        let (delta, b) = read_leb(&frame[a..])?;
        // The reserved sites are LAST_RESERVED and below. A stream with inline records names only the sites they declared
        // (a host's ids are its records' addresses); otherwise records sit at 4-byte steps in a section under 64 KiB
        // (`linker/sites.x`), and are the image's own once it is known.
        let record = id > LAST_RESERVED;
        let valid = match (&self.inline, record) {
            (_, false) => true,
            (Some(declared), true) => declared.contains(&id),
            (None, true) => {
                id >= FIRST_RECORD as u64
                    && id % 4 == 0
                    && id < 1 << 16
                    && self.records.as_ref().is_none_or(|r| r.contains(&id))
            }
        };
        if !valid {
            return None;
        }
        let ticks = self.ticks.wrapping_add(delta);
        let payload = &frame[a + b..];
        let mut events = Vec::new();
        match id {
            // It re-anchors the clock itself.
            HEARTBEAT => {
                events.push(self.heartbeat(payload)?);
                return Some(events);
            }
            DROP => {
                // `[count u32][text u8]`: text is 1 when a text frame was among those dropped.
                let (count, rest) = take_u32(payload)?;
                let (&text, rest) = rest.split_first()?;
                rest.is_empty().then_some(())?;
                if text != 0 {
                    self.break_line();
                }
                events.push(Event::Drop { ticks, count });
            }
            RUST_LOG => events.push(rust_log(ticks, payload)?),
            PANIC => {
                let (message, rest) = take_str(payload)?;
                rest.is_empty().then_some(())?;
                events.push(Event::Panic { ticks, message });
            }
            TEXT => {
                let (&n, rest) = payload.split_first()?;
                (rest.len() == usize::from(n)).then_some(())?;
                self.text.extend_from_slice(rest);
                while let Some(nl) = self.text.iter().position(|&c| c == b'\n') {
                    let mut line: Vec<u8> = self.text.drain(..=nl).collect();
                    if std::mem::take(&mut self.broken_line) {
                        continue;
                    }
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
            BACKTRACE => {
                // `[flags u8][count u8][pc u32 × count]`.
                let (&flags, rest) = payload.split_first()?;
                let (&count, rest) = rest.split_first()?;
                (rest.len() == 4 * usize::from(count)).then_some(())?;
                let pcs = rest
                    .as_chunks::<4>()
                    .0
                    .iter()
                    .map(|pc| u32::from_le_bytes(*pc))
                    .collect();
                events.push(Event::Backtrace {
                    ticks,
                    scanned: flags & BACKTRACE_SCANNED != 0,
                    truncated: flags & BACKTRACE_TRUNCATED != 0,
                    pcs,
                });
            }
            RECORD => {
                let (declared, site) = inline_record(payload)?;
                self.inline.get_or_insert_default().insert(declared);
                events.push(Event::Record {
                    ticks,
                    id: declared,
                    site,
                });
            }
            TASK => {
                let (&code, rest) = payload.split_first()?;
                let (executor, rest) = take_u32(rest)?;
                let (task, rest) = take_u32(rest)?;
                rest.is_empty().then_some(())?;
                events.push(Event::Task {
                    ticks,
                    executor,
                    task,
                    what: TaskEvent::from_code(code)?,
                });
            }
            IRQ_SLOT => {
                let (&slot, rest) = payload.split_first()?;
                let irq = u16::from_le_bytes(rest.try_into().ok()?);
                events.push(Event::IrqSlot { ticks, slot, irq });
            }
            id => events.push(Event::Log {
                ticks,
                id,
                args: payload.to_vec(),
            }),
        }
        self.ticks = ticks;
        Some(events)
    }

    /// A heartbeat: it carries the clock, so the frame's own Δt is not used.
    fn heartbeat(&mut self, payload: &[u8]) -> Option<Event> {
        let (&version, rest) = payload.split_first()?;
        (version == 1).then_some(())?;
        let (&id_len, rest) = rest.split_first()?;
        let build_id = rest.get(..usize::from(id_len))?.to_vec();
        let rest = &rest[usize::from(id_len)..];
        let (tick_hz, rest) = take_u32(rest)?;
        let device_ticks = u64::from_le_bytes(rest.get(..8)?.try_into().ok()?);
        let (drops, rest) = take_u32(&rest[8..])?;
        rest.is_empty().then_some(())?;
        // The device's own count re-anchors the clock, whatever the frame's Δt says: a late reader's time starts right.
        self.ticks = device_ticks;
        if tick_hz != 0 {
            self.tick_hz = tick_hz;
        }
        Some(Event::Heartbeat {
            ticks: device_ticks,
            build_id,
            tick_hz,
            drops,
        })
    }
}

/// An inline record's payload: its site id and record.
fn inline_record(payload: &[u8]) -> Option<(u64, DeviceSite)> {
    let (id, n) = read_leb(payload)?;
    let rest = &payload[n..];
    let (&kind, rest) = rest.split_first()?;
    let (&level, rest) = rest.split_first()?;
    let (&arg_count, rest) = rest.split_first()?;
    let (arg_types, rest) = rest.split_at_checked(usize::from(arg_count))?;
    let (channel, rest) = take_str(rest)?;
    let format_len = usize::from(u16::from_le_bytes(rest.get(..2)?.try_into().ok()?));
    let (format, rest) = rest.get(2..)?.split_at_checked(format_len)?;
    // A location, when the record carries one: the file's length (u16), the file, the line (u32).
    let location = if rest.is_empty() {
        None
    } else {
        let file_len = usize::from(u16::from_le_bytes(rest.get(..2)?.try_into().ok()?));
        let (file, rest) = rest.get(2..)?.split_at_checked(file_len)?;
        let line = u32::from_le_bytes(rest.try_into().ok()?);
        Some((String::from_utf8(file.to_vec()).ok()?, line))
    };
    // A record only as the encoders write one: a garbled frame that reads as one must not declare an id, which would
    // make the frames that follow look valid.
    let declared = true
        && id >= 16
        && id % 4 == 0
        && (crate::KIND_LOG..=crate::KIND_STAT).contains(&kind)
        && usize::from(level) < crate::LEVEL_NAMES.len()
        && arg_types
            .iter()
            .all(|&code| crate::args::ArgType::from_code(code).is_some())
        && !channel.is_empty()
        && !channel.contains(char::REPLACEMENT_CHARACTER);
    declared.then_some(())?;
    Some((
        id,
        DeviceSite {
            at: 0,
            kind,
            level,
            arg_types: arg_types.to_vec(),
            channel,
            format: String::from_utf8(format.to_vec()).ok()?,
            location,
        },
    ))
}

fn rust_log(ticks: u64, payload: &[u8]) -> Option<Event> {
    let (&level, rest) = payload.split_first()?;
    let (target, rest) = take_str(rest)?;
    let (file, rest) = take_u32(rest)?;
    let file_len = u16::from_le_bytes(rest.get(..2)?.try_into().ok()?);
    let (line, rest) = take_u32(&rest[2..])?;
    let (message, rest) = take_str(rest)?;
    rest.is_empty().then_some(())?;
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
    fn a_task_frame_carries_what_happened_to_which_task_on_which_executor() {
        let mut d = Decoder::new();
        let mut bytes = Vec::new();
        for what in 0..6u8 {
            let mut payload = vec![what];
            payload.extend_from_slice(&0x2005_de08u32.to_le_bytes());
            payload.extend_from_slice(&0x2005_19e0u32.to_le_bytes());
            bytes.extend(frame(8, 1, &payload));
        }
        let got: Vec<TaskEvent> = d
            .feed(&bytes)
            .into_iter()
            .map(|e| match e {
                Event::Task {
                    executor: 0x2005_de08,
                    task: 0x2005_19e0,
                    what,
                    ..
                } => what,
                other => panic!("{other:?}"),
            })
            .collect();
        use TaskEvent::*;
        assert_eq!(got, [New, Ready, Begin, End, Gone, Idle]);
    }

    #[test]
    fn an_irq_slot_frame_names_the_interrupt_a_context_is() {
        let mut d = Decoder::new();
        let mut bytes = frame(7, 1, &[16, 73, 0]);
        bytes.extend(frame(7, 2, &[17, 0x0a, 0x01]));
        assert_eq!(
            d.feed(&bytes),
            vec![
                Event::IrqSlot {
                    ticks: 1,
                    slot: 16,
                    irq: 73
                },
                Event::IrqSlot {
                    ticks: 3,
                    slot: 17,
                    irq: 266
                },
            ]
        );
    }

    fn leb(mut v: u64) -> Vec<u8> {
        let mut out = Vec::new();
        loop {
            let b = (v & 0x7f) as u8;
            v >>= 7;
            if v == 0 {
                out.push(b);
                return out;
            }
            out.push(b | 0x80);
        }
    }

    fn record_payload(id: u64, kind: u8, format: &str) -> Vec<u8> {
        let mut p = leb(id);
        p.extend_from_slice(&[kind, 2, 0, 5]);
        p.extend_from_slice(b"audio");
        p.extend_from_slice(&(format.len() as u16).to_le_bytes());
        p.extend_from_slice(format.as_bytes());
        p
    }

    fn site_frame(id: u64, delta: u8, payload: &[u8]) -> Vec<u8> {
        let mut body = leb(id);
        body.push(delta);
        body.extend_from_slice(payload);
        let mut f = vec![body.len() as u8];
        f.extend(body);
        f
    }

    #[test]
    fn an_inline_record_declares_a_site_the_next_frames_may_name() {
        // A host record's address: wide.
        let id = 0x7f12_3456_7898u64;
        let mut bytes = frame(RECORD as u8, 0, &record_payload(id, 1, "hello"));
        bytes.extend(site_frame(id, 5, &[]));
        let events = Decoder::new().feed(&bytes);
        assert!(
            matches!(&events[0], Event::Record { id: i, site, .. } if *i == id && site.format == "hello" && site.channel == "audio"),
            "{events:?}"
        );
        assert_eq!(
            events[1],
            Event::Log {
                ticks: 5,
                id,
                args: vec![]
            }
        );
    }

    #[test]
    fn a_frame_naming_an_undeclared_site_after_inline_records_is_passed_over() {
        let mut bytes = frame(RECORD as u8, 0, &record_payload(0x1000, 1, "a"));
        bytes.extend(site_frame(0x1018, 1, &[]));
        let events = Decoder::new().feed(&bytes);
        assert!(
            events.iter().all(|e| !matches!(e, Event::Log { .. })),
            "{events:?}"
        );
    }

    #[test]
    fn a_short_inline_record_is_malformed() {
        let mut payload = record_payload(0x1000, 1, "abc");
        payload.pop();
        let events = Decoder::new().feed(&frame(RECORD as u8, 0, &payload));
        assert!(
            events.iter().all(|e| !matches!(e, Event::Record { .. })),
            "{events:?}"
        );
    }

    #[test]
    fn a_record_no_encoder_writes_declares_nothing() {
        for payload in [
            record_payload(0x1000, 9, "a"), // no such kind
            record_payload(0x1002, 1, "a"), // not a record's alignment
            record_payload(8, 1, "a"),      // a reserved id
            {
                let mut p = record_payload(0x1000, 1, "a");
                p[3] = 9; // no such level
                p
            },
        ] {
            let events = Decoder::new().feed(&frame(RECORD as u8, 0, &payload));
            assert!(
                events.iter().all(|e| !matches!(e, Event::Record { .. })),
                "{events:?}"
            );
        }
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
        // Two dropped, a text frame among them.
        bytes.extend(frame(1, 1, &[2, 0, 0, 0, 1]));
        // The tail of the broken line, up to its end, is not a line; the next one is.
        bytes.extend(frame(4, 1, &[2, b'f', b'\n']));
        bytes.extend(frame(4, 1, &[2, b'g', b'\n']));
        assert_eq!(
            d.feed(&bytes),
            vec![
                Event::Text {
                    ticks: 2,
                    line: "abcd".into()
                },
                Event::Drop { ticks: 3, count: 2 },
                Event::Text {
                    ticks: 5,
                    line: "g".into()
                },
            ]
        );
    }

    #[test]
    fn a_drop_without_text_keeps_the_next_line() {
        let mut d = Decoder::new();
        let mut bytes = frame(1, 1, &[1, 0, 0, 0, 0]);
        bytes.extend(frame(4, 1, &[2, b'f', b'\n']));
        assert_eq!(
            d.feed(&bytes),
            vec![
                Event::Drop { ticks: 1, count: 1 },
                Event::Text {
                    ticks: 2,
                    line: "f".into()
                },
            ]
        );
    }

    #[test]
    fn garbage_is_passed_over_to_the_next_whole_frame() {
        let mut d = Decoder::new();
        // The CLI knows the image's records; garbage rarely names one.
        d.set_records([16]);
        // A banner's worth of text where frames should be, then frames.
        let mut bytes = b"SEGGER J-Link\r\n".to_vec();
        // A garbage length byte frames up to 255 bytes, so it is judged once that many have come.
        for _ in 0..64 {
            bytes.extend(frame(4, 0, &[3, b'o', b'k', b'\n']));
        }
        let events = d.feed(&bytes);
        let Some(Event::Resync { bytes: skipped, .. }) = events.first() else {
            panic!("no resync first: {events:?}");
        };
        assert!(*skipped > 0);
        // In step again: the lines that follow are whole (the first may be the broken one's end).
        assert!(events.len() > 60, "{events:?}");
        assert!(
            events[2..]
                .iter()
                .all(|e| matches!(e, Event::Text { line, .. } if line == "ok"))
        );
    }

    #[test]
    fn a_frame_naming_no_record_or_short_of_its_text_is_malformed() {
        // Site 18 is between two records; a text frame that claims 9 bytes carries 1.
        for bad in [frame(18, 1, &[]), frame(4, 1, &[9, b'x'])] {
            let mut d = Decoder::new();
            let mut bytes = bad;
            for _ in 0..64 {
                bytes.extend(frame(4, 0, &[2, b'y', b'\n']));
            }
            let events = d.feed(&bytes);
            assert!(
                matches!(events.first(), Some(Event::Resync { .. })),
                "{events:?}"
            );
            assert!(events.len() > 60, "{events:?}");
        }
    }

    #[test]
    fn a_huge_time_delta_wraps_without_panicking() {
        let mut d = Decoder::new();
        let mut bytes = vec![12, 4];
        bytes.extend_from_slice(&[0xff; 9]);
        bytes.extend_from_slice(&[0x01, 0]);
        d.feed(&bytes);
        bytes = vec![12, 4];
        bytes.extend_from_slice(&[0xff; 9]);
        bytes.extend_from_slice(&[0x01, 0]);
        d.feed(&bytes);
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
    fn a_backtrace_decodes_its_flags_and_pcs() {
        let mut d = Decoder::new();
        let mut p = vec![BACKTRACE_SCANNED | BACKTRACE_TRUNCATED, 2];
        p.extend_from_slice(&0x2001_0004u32.to_le_bytes());
        p.extend_from_slice(&0x2002_0010u32.to_le_bytes());
        assert_eq!(
            d.feed(&frame(5, 3, &p)),
            vec![Event::Backtrace {
                ticks: 3,
                scanned: true,
                truncated: true,
                pcs: vec![0x2001_0004, 0x2002_0010],
            }]
        );
    }

    #[test]
    fn a_backtrace_short_of_its_pcs_is_malformed() {
        let mut d = Decoder::new();
        let mut bytes = frame(5, 0, &[0, 2, 1, 2, 3, 4]);
        for _ in 0..8 {
            bytes.extend(frame(4, 0, &[2, b'y', b'\n']));
        }
        assert!(matches!(d.feed(&bytes).first(), Some(Event::Resync { .. })));
    }

    #[test]
    fn an_inline_record_may_carry_its_location() {
        let mut payload = record_payload(0x1000, 1, "hi");
        payload.extend_from_slice(&7u16.to_le_bytes());
        payload.extend_from_slice(b"main.rs");
        payload.extend_from_slice(&42u32.to_le_bytes());
        let events = Decoder::new().feed(&frame(RECORD as u8, 0, &payload));
        assert!(
            matches!(&events[0], Event::Record { site, .. } if site.location == Some(("main.rs".into(), 42))),
            "{events:?}"
        );
    }

    #[test]
    fn an_inline_record_short_of_its_location_declares_nothing() {
        let mut payload = record_payload(0x1000, 1, "hi");
        payload.extend_from_slice(&7u16.to_le_bytes());
        payload.extend_from_slice(b"main");
        let events = Decoder::new().feed(&frame(RECORD as u8, 0, &payload));
        assert!(
            !events.iter().any(|e| matches!(e, Event::Record { .. })),
            "{events:?}"
        );
    }

    #[test]
    fn a_device_record_with_the_location_flag_reads_its_tail_and_the_next_record() {
        let mut section = vec![0u8; 16];
        section.extend_from_slice(&0x100u32.to_le_bytes()); // at
        section.extend_from_slice(&[1, 2, 0, 4]); // log, info, no arguments, a channel of 4
        section.extend_from_slice(&3u16.to_le_bytes()); // a format of 3
        section.extend_from_slice(&crate::device_site::HAS_LOCATION.to_le_bytes());
        section.extend_from_slice(b"rust"); // 28..32
        section.extend_from_slice(b"abc"); // 32..35
        section.push(0); // to 2
        section.extend_from_slice(&4u16.to_le_bytes()); // 36..38
        section.extend_from_slice(b"a.rs"); // 38..42
        section.extend_from_slice(&[0, 0]); // to 4
        section.extend_from_slice(&9u32.to_le_bytes()); // 44..48
        section.extend_from_slice(&0x200u32.to_le_bytes()); // the next record, at 48
        section.extend_from_slice(&[1, 2, 0, 2, 2, 0, 0, 0]);
        section.extend_from_slice(b"uihi");
        let sites = device_sites(&section);
        assert_eq!(sites[&16].format, "abc");
        assert_eq!(sites[&16].location, Some(("a.rs".into(), 9)));
        assert_eq!(sites[&48].at, 0x200);
        assert_eq!(sites[&48].location, None);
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
