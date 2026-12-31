//! The timed output service's logic, without hardware: the MIDI ports' senders and the CV and gate events, keyed by
//! play-timeline stamps, and the decision of what is due. The device runs it from the output timer's interrupt and
//! after every submit; the host after every submit and render block. Both pass their CV and gate hardware as
//! [`Outputs`] and their MIDI ports as `deluge_midi` links.
//!
//! A stamp is a frame on the play timeline (wrapping, compared by signed difference). An event is due once the play
//! position is within a sample of its stamp; a CV word [`Config::cv_lead_micros`] earlier, so the DAC has settled when
//! its gate switches. [`STAMP_NOW`] is due at once and sorts before every real stamp.
//!
//! Each MIDI port's [`Sender`] keeps its queue, its encoder and the messages held behind an open SysEx, and drops them
//! when its link's identity changes (another computer connection, another device in a hosted slot): nothing queued
//! for one connection reaches the next.
//!
//! What could not go out is tried again soon: [`RETRY_MICROS`] on, or a USB frame ([`USB_FRAME_MICROS`]) for a hosted
//! device, and for the computer when its link has no room at all. A host that reads its MIDI frees room within a frame;
//! one that reads nothing (a computer with the cable in and no MIDI input open) leaves the link full for as long as a
//! song sends to it, and at [`RETRY_MICROS`] the output timer's interrupt then ran 5,000–9,000 times a second.

use deluge_midi::connection::{EntryQueue, Link, Next, PacketQueue, SendError, Sender, When};
use deluge_midi::wire::Ump;
use heapless::Vec;

/// The stamp for "as soon as possible".
pub use deluge_midi::connection::STAMP_NOW;

/// Microseconds per frame at 44.1 kHz, Q16 (1e6 / 44100 · 65536, rounded).
pub const MICROS_PER_FRAME_Q16: u64 = 1_486_078;
/// How soon to try again when something due could not go out.
pub const RETRY_MICROS: u64 = 100;
/// The most packets one fire sends the computer. A fire runs with interrupts masked and each packet costs about
/// 0.3 µs on the device, so a long SysEx goes out over several fires, [`RETRY_MICROS`] apart, rather than in one; the
/// host takes far fewer packets than this in that time.
pub const USB_PACKETS_PER_FIRE: usize = 32;
/// The hosted ports: one a hosted slot.
pub const HOSTED_PORTS: usize = 6;
/// The most packets one fire sends a hosted device: with every port busy, a fire stays short.
pub const HOSTED_PACKETS_PER_FIRE: usize = 8;
/// A USB frame. A hosted port that could not take everything due is tried again a frame on, the most often a hosted
/// device's queue drains, so a slow or stuck device does not fire the service every [`RETRY_MICROS`]. So is the
/// computer's port when its link has no room: a host reading it frees room for the next fire within a frame, and one
/// that reads nothing (a computer with the cable in and no MIDI input open) would otherwise fire the service every
/// [`RETRY_MICROS`] for as long as a song sends to it.
pub const USB_FRAME_MICROS: u64 = 1_000;
/// CV channels; CV channel `n` gates gate channel `n`.
pub const NUM_CV: usize = 2;
pub const NUM_GATES: usize = 4;
const DIN_ENTRIES: usize = 256;
const DIN_BYTES: usize = 1024;
pub(crate) const USB_PACKETS: usize = 1024;
/// Messages held on DIN behind an open SysEx (a held message is at most 3 bytes).
const DIN_HELD: usize = 64;
/// Messages held on the computer's port behind their group's open SysEx.
pub(crate) const USB_HELD: usize = 256;
/// A hosted port's queue, and the messages it holds behind an open SysEx.
pub const HOSTED_PACKETS: usize = 256;
pub(crate) const HOSTED_HELD: usize = 64;
const EDGES: usize = 16;
/// An event sent more than this many frames after its stamp is late.
const LATE_FRAMES: i32 = 1;

/// DIN's sender: whole messages as byte entries.
pub type DinOut<L> = Sender<L, EntryQueue<DIN_ENTRIES, DIN_BYTES>, DIN_HELD>;
/// The computer's sender.
pub type ComputerOut<L> =
    Sender<L, PacketQueue<[u8; 4], USB_PACKETS, USB_PACKETS_PER_FIRE>, USB_HELD>;
/// A hosted slot's sender.
pub type HostedOut<L> =
    Sender<L, PacketQueue<[u8; 4], HOSTED_PACKETS, HOSTED_PACKETS_PER_FIRE>, HOSTED_HELD>;

/// A MIDI port the service sends on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Port {
    Din,
    /// The computer the Deluge is plugged into.
    Computer,
    /// Hosted slot `n`'s device.
    Hosted(usize),
}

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

/// The play position and the clock deadlines are returned on, read together.
#[derive(Clone, Copy, Debug)]
pub struct Clock {
    pub frame: u32,
    pub micros: u64,
}

/// The CV and gate hardware the service drives. Every call returns at once.
pub trait Outputs {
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
    /// Fires: after every submit (a stats read too) and at every output timer interrupt. This and the counts below
    /// wrap.
    pub fires: u32,
    /// Fires that left nothing scheduled (messages held behind an open SysEx wait on its end, not on a fire).
    pub fires_idle: u32,
    /// Fires that left a retry pending because a due CV word found the bus busy. The fire may come back sooner, for
    /// something due before the retry; so for the counts below.
    pub retries_cv: u32,
    /// Fires that left a retry pending because a due gate edge waits for its CV word.
    pub retries_gate: u32,
    /// Fires that left a retry pending for DIN: its link short of room, its share of the fire spent, or held messages
    /// released.
    pub retries_din: u32,
    /// The same for the computer's port.
    pub retries_computer: u32,
    /// Those of `retries_computer` whose link had no room, its retry a USB frame on.
    pub retries_computer_full: u32,
    /// The same for any hosted port.
    pub retries_hosted: u32,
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

/// Whether an event stamped `stamp` and sent at `now` is late.
fn is_late(stamp: u32, now: u32) -> bool {
    stamp != STAMP_NOW && (now.wrapping_sub(stamp) as i32) > LATE_FRAMES
}

/// The play timeline as the senders see it: a stamp within the tolerance of now is due.
struct Timeline<'a> {
    config: &'a Config,
    now: Clock,
}

impl When for Timeline<'_> {
    fn until(&self, stamp: u32) -> u64 {
        let until = self.config.until(stamp, self.now);
        if until > self.config.tolerance_micros {
            until
        } else {
            0
        }
    }
    fn late(&self, stamp: u32) -> bool {
        is_late(stamp, self.now.frame)
    }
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

/// The senders and the CV and gate queues.
pub struct Service<D, C, H>
where
    D: Link<Frame = u8>,
    C: Link<Frame = [u8; 4]>,
    H: Link<Frame = [u8; 4]>,
{
    din: DinOut<D>,
    computer: ComputerOut<C>,
    hosted: [HostedOut<H>; HOSTED_PORTS],
    cv: [Edges<u16>; NUM_CV],
    /// Each edge's level, and whether it switches without waiting for its channel's CV.
    gates: [Edges<GateEdge>; NUM_GATES],
    /// The CV and gate queues' own counts; the senders keep theirs.
    stats: Stats,
}

impl<D, C, H> Service<D, C, H>
where
    D: Link<Frame = u8>,
    C: Link<Frame = [u8; 4]>,
    H: Link<Frame = [u8; 4]>,
{
    pub fn new(din: D, computer: C, hosted: [H; HOSTED_PORTS]) -> Self {
        let [h0, h1, h2, h3, h4, h5] = hosted;
        Self {
            din: Sender::with_queue(din, EntryQueue::new()),
            computer: Sender::with_queue(computer, PacketQueue::new()),
            hosted: [
                Sender::with_queue(h0, PacketQueue::new()),
                Sender::with_queue(h1, PacketQueue::new()),
                Sender::with_queue(h2, PacketQueue::new()),
                Sender::with_queue(h3, PacketQueue::new()),
                Sender::with_queue(h4, PacketQueue::new()),
                Sender::with_queue(h5, PacketQueue::new()),
            ],
            cv: [const { Vec::new() }; NUM_CV],
            gates: [const { Vec::new() }; NUM_GATES],
            stats: Stats::default(),
        }
    }

    /// Queue UMP packets on `port`, encoded for its wire at once: one whole SysEx batch (type 0x3 packets), or one
    /// message, by the senders' rules (`deluge_midi::connection::Sender`): a batch is queued whole or not at all, and
    /// a refused one is not counted as dropped; a message written while its SysEx is open is held, in order with its
    /// stamp, until that SysEx ends, real-time messages excepted; a message with no room, or that no wire carries, is
    /// refused and counted as dropped.
    pub fn push_ump(&mut self, port: Port, packets: &[Ump], stamp: u32) -> Result<(), SendError> {
        match port {
            Port::Din => self.din.try_send_at(stamp, packets),
            Port::Computer => self.computer.try_send_at(stamp, packets),
            Port::Hosted(slot) => self
                .hosted
                .get_mut(slot)
                .ok_or(SendError::NoConnection)?
                .try_send_at(stamp, packets),
        }
    }

    /// MIDI 1.0 bytes `port` can take now: DIN's free bytes (none when its entries are full), a USB port's free
    /// packets times three.
    pub fn ump_room(&self, port: Port) -> usize {
        match port {
            Port::Din => self.din.room(),
            Port::Computer => self.computer.room(),
            Port::Hosted(slot) => self.hosted.get(slot).map_or(0, |h| h.room()),
        }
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
        let mut stats = self.stats;
        let senders = [self.din.stats(), self.computer.stats()]
            .into_iter()
            .chain(self.hosted.iter().map(|h| h.stats()));
        for sender in senders {
            stats.late += sender.late;
            stats.dropped += sender.dropped;
        }
        stats
    }

    /// Send everything due at `now`. Returns when to fire again, on `now.micros`'s clock: the earliest event still
    /// queued, or a retry from now if something due couldn't go out or was past a port's share of a fire
    /// ([`RETRY_MICROS`]; [`USB_FRAME_MICROS`] for a hosted device, and for the computer's port when its link has no
    /// room); `None` when nothing is queued.
    pub fn fire(&mut self, config: &Config, now: Clock, out: &mut impl Outputs) -> Option<u64> {
        let tolerance = config.tolerance_micros;
        self.stats.fires = self.stats.fires.wrapping_add(1);
        let mut cv_blocked = false;
        let mut gate_waits = false;
        let mut next = u64::MAX;
        for ch in 0..NUM_CV {
            while let Some(&(stamp, value)) = self.cv[ch].first() {
                let until = config.cv_until(stamp, now);
                if until > tolerance {
                    next = next.min(until);
                    break;
                }
                if !out.cv_write(ch as u8, value) {
                    cv_blocked = true;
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
                    gate_waits = true;
                    break;
                }
                out.gate_set(ch as u8, edge.level);
                if is_late(stamp, now.frame) {
                    self.stats.late += 1;
                }
                self.gates[ch].remove(0);
            }
        }

        let timeline = Timeline { config, now };
        // Which kinds of port asked to be tried again, by these indices
        const DIN: usize = 0;
        const COMPUTER: usize = 1;
        const HOSTED: usize = 2;
        let mut room = [false; 3];
        let mut computer_full = false;
        let pumped = [
            (self.din.pump(&timeline), RETRY_MICROS, DIN),
            (self.computer.pump(&timeline), RETRY_MICROS, COMPUTER),
        ]
        .into_iter()
        .chain(
            self.hosted
                .iter_mut()
                .map(|h| (h.pump(&timeline), USB_FRAME_MICROS, HOSTED)),
        );
        for (pump, retry, kind) in pumped {
            match pump {
                Next::Idle => {}
                Next::In(wait) => next = next.min(wait),
                // Room is short, a port's share of the fire is spent, or held messages were released
                Next::Room(wait) => {
                    room[kind] = true;
                    // Room is all a full computer link lacks, and its host frees none before its next read
                    let full = kind == COMPUTER && self.computer.link().free() == 0;
                    computer_full |= full;
                    let retry = if full { USB_FRAME_MICROS } else { retry };
                    next = next.min(wait.map_or(retry, |wait| wait.min(retry)));
                }
            }
        }
        if cv_blocked || gate_waits {
            next = next.min(RETRY_MICROS);
        }
        let counts = [
            (cv_blocked, &mut self.stats.retries_cv),
            (gate_waits, &mut self.stats.retries_gate),
            (room[DIN], &mut self.stats.retries_din),
            (room[COMPUTER], &mut self.stats.retries_computer),
            (computer_full, &mut self.stats.retries_computer_full),
            (room[HOSTED], &mut self.stats.retries_hosted),
            (next == u64::MAX, &mut self.stats.fires_idle),
        ];
        for (hit, count) in counts {
            *count = count.wrapping_add(u32::from(hit));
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
