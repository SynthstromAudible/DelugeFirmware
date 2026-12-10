//! The timed output service's logic, without hardware: queues of MIDI, CV and gate events keyed by
//! play-timeline stamps, and the decision of what is due. The device runs it from the output
//! timer's interrupt and after every submit; the host after every submit and render block. Both
//! pass their hardware as [`Outputs`].
//!
//! A stamp is a frame on the play timeline (wrapping, compared by signed difference). An event is
//! due once the play position is within a sample of its stamp; a CV word [`Config::cv_lead_micros`]
//! earlier, so the DAC has settled when its gate switches. [`STAMP_NOW`] is due at once and sorts
//! before every real stamp.

use deluge_midi_wire::{DinEncoder, Ump, UsbEncoder, kind, sysex7_bytes};
use heapless::{Deque, Vec};

/// The stamp for "as soon as possible".
pub const STAMP_NOW: u32 = 0;
/// Microseconds per frame at 44.1 kHz, Q16 (1e6 / 44100 · 65536, rounded).
pub const MICROS_PER_FRAME_Q16: u64 = 1_486_078;
/// How soon to try again when something due could not go out.
pub const RETRY_MICROS: u64 = 100;

/// The most USB packets one fire sends. A fire runs with interrupts masked and each packet costs
/// about 0.3 µs on the device, so a long SysEx goes out over several fires, [`RETRY_MICROS`] apart,
/// rather than in one; the host takes far fewer packets than this in that time.
pub const USB_PACKETS_PER_FIRE: usize = 32;
/// The DIN port's queue.
pub const DIN: usize = 0;
/// The USB peripheral port's queue.
pub const USB: usize = 1;
/// CV channels; CV channel `n` gates gate channel `n`.
pub const NUM_CV: usize = 2;
pub const NUM_GATES: usize = 4;

const DIN_ENTRIES: usize = 256;
const DIN_BYTES: usize = 1024;
pub(crate) const USB_PACKETS: usize = 1024;
/// Messages held on DIN behind an open SysEx (a held message is at most 3 bytes).
const DIN_HELD: usize = 64;
/// Messages held on USB behind their group's open SysEx.
pub(crate) const USB_HELD: usize = 256;
/// Holding slots only a note-off may take, a quarter of each holding queue: a long SysEx on a
/// busy port refuses new notes before it refuses the note-offs that end the ones already held.
const DIN_NOTE_OFF_RESERVE: usize = DIN_HELD / 4;
const USB_NOTE_OFF_RESERVE: usize = USB_HELD / 4;
const EDGES: usize = 16;
/// An event sent more than this many frames after its stamp is late.
const LATE_FRAMES: i32 = 1;

pub struct Config {
    /// The furthest ahead a stamp may be: the output latency. One further ahead is stale (the
    /// render hasn't run for a while) and goes at once.
    pub max_ahead_frames: u32,
    /// How long before its stamp a CV word is written.
    pub cv_lead_micros: u64,
    /// How early an event may go: about a sample.
    pub tolerance_micros: u64,
}

impl Config {
    /// Microseconds from `now` until `stamp` is due.
    fn until(&self, stamp: u32, now: Clock) -> u64 {
        micros_for_frames(frames_until(stamp, now.frame, self.max_ahead_frames))
    }

    /// Microseconds from `now` until a CV word stamped `stamp` is written.
    fn cv_until(&self, stamp: u32, now: Clock) -> u64 {
        self.until(stamp, now).saturating_sub(self.cv_lead_micros)
    }
}

impl Default for Service {
    fn default() -> Self {
        Self::new()
    }
}

/// The play position and the clock deadlines are returned on, read together.
#[derive(Clone, Copy, Debug)]
pub struct Clock {
    pub frame: u32,
    pub micros: u64,
}

/// The hardware the service drives. Every call returns at once.
pub trait Outputs {
    /// Put as much of `bytes` in the DIN transmit FIFO as fits; returns how much.
    fn din_write(&mut self, bytes: &[u8]) -> usize;
    /// Queue one USB-MIDI event packet; false if the queue is full.
    fn usb_send(&mut self, packet: [u8; 4]) -> bool;
    /// Set gate `channel`'s pin to `level`.
    fn gate_set(&mut self, channel: u8, level: bool);
    /// Write CV `channel`'s DAC word; false, writing nothing, while the bus is busy.
    fn cv_write(&mut self, channel: u8, value: u16) -> bool;
}

#[derive(Default, Clone, Copy, Debug, PartialEq, Eq)]
pub struct Stats {
    /// Events sent more than a sample after their stamp.
    pub late: u32,
    /// Events refused because their queue was full.
    pub dropped: u32,
    /// CV words among `late`.
    pub cv_late: u32,
}

/// Frames from `play_now` until `stamp`: 0 for [`STAMP_NOW`], a stamp at or behind the play
/// position, or one more than `max_ahead` frames ahead (stale).
pub fn frames_until(stamp: u32, play_now: u32, max_ahead: u32) -> u32 {
    if stamp == STAMP_NOW {
        return 0;
    }
    let ahead = stamp.wrapping_sub(play_now) as i32;
    if ahead <= 0 || ahead as u32 > max_ahead {
        0
    } else {
        ahead as u32
    }
}

/// `frames` in microseconds, without a division.
pub fn micros_for_frames(frames: u32) -> u64 {
    (u64::from(frames) * MICROS_PER_FRAME_Q16) >> 16
}

/// Whether `a` goes no later than `b`: NOW before every real stamp, real stamps by signed
/// difference.
fn no_later(a: u32, b: u32) -> bool {
    match (a == STAMP_NOW, b == STAMP_NOW) {
        (true, _) => true,
        (false, true) => false,
        (false, false) => (b.wrapping_sub(a) as i32) >= 0,
    }
}

/// Whether `ump` is a system real-time message (`F8`–`FF`), which may go inside a SysEx.
fn is_realtime(ump: &Ump) -> bool {
    ump.kind() == kind::SYSTEM && (ump.words[0] >> 16) & 0xFF >= 0xF8
}

/// Whether `ump` is a note-off: `8n`, or `9n` with velocity 0.
fn is_note_off(ump: &Ump) -> bool {
    let w0 = ump.words[0];
    let status = (w0 >> 16) & 0xF0;
    ump.kind() == kind::MIDI1_VOICE && (status == 0x80 || (status == 0x90 && w0 & 0x7F == 0))
}

/// Whether the USB-MIDI packet `p` starts a message: everything but a SysEx's second and later
/// packets. Lateness is counted once a message, as on DIN.
fn starts_message(p: [u8; 4]) -> bool {
    !matches!(p[0] & 0x0F, 0x4..=0x7) || p[1] == 0xF0
}

/// Whether an event stamped `stamp` and sent at `now` is late.
fn is_late(stamp: u32, now: u32) -> bool {
    stamp != STAMP_NOW && (now.wrapping_sub(stamp) as i32) > LATE_FRAMES
}

struct DinEntry {
    stamp: u32,
    len: u16,
    /// Bytes of it already in the FIFO.
    sent: u16,
}

type Edges<T> = Vec<(u32, T), EDGES>;

#[derive(Clone, Copy)]
struct GateEdge {
    level: bool,
    /// Switches as soon as it is due, whatever CV is still to be written ([`Service::gate_now`]).
    ignores_cv: bool,
}

/// Insert `(stamp, value)` after every edge that goes no later than it.
fn insert_edge<T>(edges: &mut Edges<T>, stamp: u32, value: T) -> bool {
    let at = edges
        .iter()
        .position(|(s, _)| !no_later(*s, stamp))
        .unwrap_or(edges.len());
    edges.insert(at, (stamp, value)).is_ok()
}

/// The queues. All-zero bytes is a valid empty service, so it can live in zeroed memory.
pub struct Service {
    din: Deque<DinEntry, DIN_ENTRIES>,
    din_bytes: Deque<u8, DIN_BYTES>,
    usb: Deque<(u32, [u8; 4]), USB_PACKETS>,
    din_encoder: DinEncoder,
    usb_encoder: UsbEncoder,
    /// Messages written while DIN's SysEx was open, with their stamps, in order.
    din_held: Deque<(u32, Ump), DIN_HELD>,
    /// Messages written while their group's SysEx was open, with their stamps, in order.
    usb_held: Deque<(u32, Ump), USB_HELD>,
    /// How many of `usb_held` are each group's.
    usb_held_by_group: [u16; 16],
    cv: [Edges<u16>; NUM_CV],
    /// Each edge's level, and whether it switches without waiting for its channel's CV.
    gates: [Edges<GateEdge>; NUM_GATES],
    stats: Stats,
}

impl Service {
    pub const fn new() -> Self {
        Self {
            din: Deque::new(),
            din_bytes: Deque::new(),
            usb: Deque::new(),
            din_encoder: DinEncoder::new(),
            usb_encoder: UsbEncoder::new(),
            din_held: Deque::new(),
            usb_held: Deque::new(),
            usb_held_by_group: [0; 16],
            cv: [const { Vec::new() }; NUM_CV],
            gates: [const { Vec::new() }; NUM_GATES],
            stats: Stats {
                late: 0,
                dropped: 0,
                cv_late: 0,
            },
        }
    }

    fn push_din(&mut self, bytes: &[u8], stamp: u32) -> bool {
        let fits = !bytes.is_empty()
            && !self.din.is_full()
            && bytes.len() <= self.din_bytes.capacity() - self.din_bytes.len();
        if !fits {
            return false;
        }
        for &b in bytes {
            // Room checked above.
            let _ = self.din_bytes.push_back(b);
        }
        let _ = self.din.push_back(DinEntry {
            stamp,
            len: bytes.len() as u16,
            sent: 0,
        });
        true
    }

    /// Queue UMP packets on `port`, encoded for its wire at once: one whole SysEx batch (type
    /// 0x3 packets), or one message.
    ///
    /// - A SysEx batch is queued whole, as one DIN entry or as its USB packets, or not at all:
    ///   false leaves the encoders as they were, so the same batch can be written again, smaller,
    ///   when there is room. A refused batch is not counted as dropped.
    /// - A message written while its SysEx is open (DIN: any; USB: its group's) is held, in
    ///   order with its stamp, and queued once that SysEx ends; real-time messages are never
    ///   held, as MIDI 1.0 lets them go between a SysEx's bytes.
    /// - False, counted as dropped, for a message with no room in the queue or the holding
    ///   queue, or a batch that is neither.
    pub fn push_ump(&mut self, port: usize, packets: &[Ump], stamp: u32) -> bool {
        let Some(first) = packets.first() else {
            return false;
        };
        if sysex7_bytes(first).is_some() {
            let ok = match port {
                DIN => self.push_din_sysex(packets, stamp),
                USB => self.push_usb_sysex(packets, stamp),
                _ => false,
            };
            if ok {
                self.release_held();
            }
            return ok;
        }
        let ok = packets.len() == 1
            && match port {
                DIN => self.push_din_message(first, stamp),
                USB => self.push_usb_message(first, stamp),
                _ => false,
            };
        if !ok {
            self.stats.dropped += 1;
        }
        ok
    }

    /// Encodes straight into the byte queue and takes the bytes back out if the batch doesn't
    /// fit, so no copy of the batch is made under the lock.
    fn push_din_sysex(&mut self, packets: &[Ump], stamp: u32) -> bool {
        if self.din.is_full() {
            return false;
        }
        let mut trial = self.din_encoder;
        let mut pushed = 0usize;
        let mut fits = true;
        'packets: for p in packets {
            if sysex7_bytes(p).is_none() {
                fits = false;
                break;
            }
            for byte in trial.push(p) {
                if self.din_bytes.push_back(byte).is_err() {
                    fits = false;
                    break 'packets;
                }
                pushed += 1;
            }
        }
        if !fits || pushed == 0 {
            for _ in 0..pushed {
                self.din_bytes.pop_back();
            }
            return false;
        }
        let _ = self.din.push_back(DinEntry {
            stamp,
            len: pushed as u16,
            sent: 0,
        }); // not full, checked above
        self.din_encoder = trial;
        true
    }

    /// Encodes straight into the packet queue and takes the packets back out if the batch
    /// doesn't fit.
    fn push_usb_sysex(&mut self, packets: &[Ump], stamp: u32) -> bool {
        let mut trial = self.usb_encoder;
        let mut pushed = 0usize;
        let mut fits = true;
        'packets: for p in packets {
            if sysex7_bytes(p).is_none() {
                fits = false;
                break;
            }
            for packet in trial.push(p) {
                if self.usb.push_back((stamp, packet)).is_err() {
                    fits = false;
                    break 'packets;
                }
                pushed += 1;
            }
        }
        if !fits {
            for _ in 0..pushed {
                self.usb.pop_back();
            }
            return false;
        }
        self.usb_encoder = trial;
        true
    }

    /// A message no port can carry is refused here, before it could be held: held, it would
    /// never encode, and everything behind it would wait for good.
    fn push_din_message(&mut self, ump: &Ump, stamp: u32) -> bool {
        if !ump.is_conforming() {
            return false;
        }
        let waits = self.din_encoder.sysex_open() || !self.din_held.is_empty();
        if waits && !is_realtime(ump) {
            if !is_note_off(ump) && self.din_held.len() >= DIN_HELD - DIN_NOTE_OFF_RESERVE {
                return false;
            }
            return self.din_held.push_back((stamp, *ump)).is_ok();
        }
        self.queue_din_message(ump, stamp)
    }

    fn push_usb_message(&mut self, ump: &Ump, stamp: u32) -> bool {
        if !ump.is_conforming() {
            return false;
        }
        let group = ump.group();
        let waits =
            self.usb_encoder.sysex_open(group) || self.usb_held_by_group[group as usize] > 0;
        if waits && !is_realtime(ump) {
            if !is_note_off(ump) && self.usb_held.len() >= USB_HELD - USB_NOTE_OFF_RESERVE {
                return false;
            }
            if self.usb_held.push_back((stamp, *ump)).is_err() {
                return false;
            }
            self.usb_held_by_group[group as usize] += 1;
            return true;
        }
        self.queue_usb_message(ump, stamp)
    }

    /// Encode a message that is not SysEx and queue it on DIN, or nothing if it doesn't fit.
    fn queue_din_message(&mut self, ump: &Ump, stamp: u32) -> bool {
        let mut trial = self.din_encoder;
        let bytes = trial.push(ump);
        if bytes.is_empty() || !self.push_din(bytes.as_slice(), stamp) {
            return false;
        }
        self.din_encoder = trial;
        true
    }

    /// Encode a message that is not SysEx and queue it on USB, or nothing if it doesn't fit.
    fn queue_usb_message(&mut self, ump: &Ump, stamp: u32) -> bool {
        let mut trial = self.usb_encoder;
        let packets = trial.push(ump);
        if packets.is_empty() || packets.len() > self.usb.capacity() - self.usb.len() {
            return false;
        }
        for &packet in packets.as_slice() {
            let _ = self.usb.push_back((stamp, packet)); // room checked above
        }
        self.usb_encoder = trial;
        true
    }

    /// Queue the held messages whose SysEx has ended, in order, as room allows.
    fn release_held(&mut self) {
        while let Some(&(stamp, ump)) = self.din_held.front() {
            if self.din_encoder.sysex_open() || !self.queue_din_message(&ump, stamp) {
                break;
            }
            self.din_held.pop_front();
        }
        // Nothing to release while every group holding messages still has its SysEx open: the
        // queue is left alone, so a long hold costs a fire nothing.
        let ready = (0..16u8).any(|group| {
            self.usb_held_by_group[group as usize] > 0 && !self.usb_encoder.sysex_open(group)
        });
        if !ready {
            return;
        }
        // A group whose SysEx is open, or whose earlier message is still held, keeps the rest
        // of its messages held behind it; once the queue is full, every group does.
        let mut blocked: u16 = 0;
        for _ in 0..self.usb_held.len() {
            let Some((stamp, ump)) = self.usb_held.pop_front() else {
                break;
            };
            let bit = 1u16 << ump.group();
            let waits = blocked & bit != 0 || self.usb_encoder.sysex_open(ump.group());
            if !waits && self.queue_usb_message(&ump, stamp) {
                self.usb_held_by_group[ump.group() as usize] -= 1;
                continue;
            }
            blocked = if waits { blocked | bit } else { u16::MAX };
            let _ = self.usb_held.push_back((stamp, ump)); // it was just taken out
        }
    }

    /// MIDI 1.0 bytes `port` can take now: DIN's free bytes (none when its entries are full),
    /// USB's free packets times three.
    pub fn ump_room(&self, port: usize) -> usize {
        match port {
            DIN if !self.din.is_full() => self.din_bytes.capacity() - self.din_bytes.len(),
            USB => (self.usb.capacity() - self.usb.len()) * 3,
            _ => 0,
        }
    }

    /// Forget the USB SysEx in progress on every group, the messages held behind them and the
    /// packets still queued: the connection they were for went, and its far end starts afresh.
    pub fn reset_usb_encoder(&mut self) {
        self.usb_encoder = UsbEncoder::new();
        self.usb_held.clear();
        self.usb_held_by_group = [0; 16];
        self.usb.clear();
    }

    /// Queue CV `channel`'s word `value` for `stamp`. A word for [`STAMP_NOW`] is the newest
    /// decision for the channel, so it replaces the words still queued.
    pub fn push_cv(&mut self, channel: usize, value: u16, stamp: u32) -> bool {
        let ok = self.cv.get_mut(channel).is_some_and(|edges| {
            if stamp == STAMP_NOW {
                edges.clear();
            }
            insert_edge(edges, stamp, value)
        });
        if !ok {
            self.stats.dropped += 1;
        }
        ok
    }

    /// Queue gate `channel`'s edge to `level` at `stamp`, after the channel's CV for a stamp no
    /// later than it. An edge for [`STAMP_NOW`] is the newest decision for the channel, so it
    /// replaces the edges still queued.
    pub fn push_gate(&mut self, channel: usize, level: bool, stamp: u32) -> bool {
        self.push_gate_edge(
            channel,
            stamp,
            GateEdge {
                level,
                ignores_cv: false,
            },
        )
    }

    /// Switch gate `channel` to `level` as soon as possible, dropping its queued edges and not
    /// waiting for its CV: a gate going off at once.
    pub fn gate_now(&mut self, channel: usize, level: bool) -> bool {
        self.push_gate_edge(
            channel,
            STAMP_NOW,
            GateEdge {
                level,
                ignores_cv: true,
            },
        )
    }

    fn push_gate_edge(&mut self, channel: usize, stamp: u32, edge: GateEdge) -> bool {
        let ok = self.gates.get_mut(channel).is_some_and(|edges| {
            if stamp == STAMP_NOW {
                edges.clear();
            }
            insert_edge(edges, stamp, edge)
        });
        if !ok {
            self.stats.dropped += 1;
        }
        ok
    }

    pub fn stats(&self) -> Stats {
        self.stats
    }

    /// Send everything due at `now`. Returns when to fire again, on `now.micros`'s clock: the
    /// earliest event still queued, or [`RETRY_MICROS`] from now if something due couldn't go out
    /// or was past this fire's [`USB_PACKETS_PER_FIRE`]; `None` when nothing is queued.
    pub fn fire(&mut self, config: &Config, now: Clock, out: &mut impl Outputs) -> Option<u64> {
        let tolerance = config.tolerance_micros;
        let mut blocked = false;
        let mut next = u64::MAX;

        for ch in 0..NUM_CV {
            while let Some(&(stamp, value)) = self.cv[ch].first() {
                let until = config.cv_until(stamp, now);
                if until > tolerance {
                    next = next.min(until);
                    break;
                }
                if !out.cv_write(ch as u8, value) {
                    blocked = true;
                    break;
                }
                if is_late(stamp, now.frame) {
                    self.stats.late += 1;
                    self.stats.cv_late += 1;
                }
                self.cv[ch].remove(0);
            }
        }

        for ch in 0..NUM_GATES {
            while let Some(&(stamp, edge)) = self.gates[ch].first() {
                let until = config.until(stamp, now);
                if until > tolerance {
                    next = next.min(until);
                    break;
                }
                // The gate's CV for this note, or an earlier one, hasn't reached the DAC.
                let cv_pending = !edge.ignores_cv
                    && self
                        .cv
                        .get(ch)
                        .and_then(|cv| cv.first())
                        .is_some_and(|&(cv_stamp, _)| no_later(cv_stamp, stamp));
                if cv_pending {
                    blocked = true;
                    break;
                }
                out.gate_set(ch as u8, edge.level);
                if is_late(stamp, now.frame) {
                    self.stats.late += 1;
                }
                self.gates[ch].remove(0);
            }
        }

        while let Some(entry) = self.din.front() {
            let (stamp, len, sent) = (entry.stamp, entry.len as usize, entry.sent as usize);
            let until = config.until(stamp, now);
            if sent == 0 && until > tolerance {
                next = next.min(until);
                break;
            }
            // The message's unsent bytes, at the front of the byte queue, in at most two pieces.
            let remaining = len - sent;
            let (a, b) = self.din_bytes.as_slices();
            let first = &a[..remaining.min(a.len())];
            let mut written = out.din_write(first);
            if written == first.len() && first.len() < remaining {
                written += out.din_write(&b[..remaining - first.len()]);
            }
            for _ in 0..written {
                self.din_bytes.pop_front();
            }
            if sent == 0 && written > 0 && is_late(stamp, now.frame) {
                self.stats.late += 1;
            }
            if written < remaining {
                if let Some(entry) = self.din.front_mut() {
                    entry.sent += written as u16;
                }
                blocked = true;
                break;
            }
            self.din.pop_front();
        }

        let mut usb_sent = 0;
        while let Some(&(stamp, packet)) = self.usb.front() {
            let until = config.until(stamp, now);
            if until > tolerance {
                next = next.min(until);
                break;
            }
            if usb_sent == USB_PACKETS_PER_FIRE {
                next = next.min(RETRY_MICROS);
                break;
            }
            usb_sent += 1;
            if !out.usb_send(packet) {
                blocked = true;
                break;
            }
            if starts_message(packet) && is_late(stamp, now.frame) {
                self.stats.late += 1;
            }
            self.usb.pop_front();
        }

        // Room has come back: held messages whose SysEx ended can be queued, and are sent on
        // the next fire.
        let held_before = self.din_held.len() + self.usb_held.len();
        self.release_held();
        if self.din_held.len() + self.usb_held.len() != held_before {
            next = next.min(RETRY_MICROS);
        }

        if blocked {
            next = next.min(RETRY_MICROS);
        }
        (next != u64::MAX).then(|| now.micros + next)
    }

    /// When the earliest CV word still queued will be written, on `now.micros`'s clock.
    pub fn next_cv_write(&self, config: &Config, now: Clock) -> Option<u64> {
        self.cv
            .iter()
            .filter_map(|edges| edges.first())
            .map(|&(stamp, _)| now.micros + config.cv_until(stamp, now))
            .min()
    }
}
