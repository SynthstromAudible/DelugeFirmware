//! `deluge_midi_read_ump`: each port's received frames (DIN bytes, USB-MIDI 1.0 packets) go through its `deluge_midi`
//! [`Receiver`] into stamped UMP packets. Decoding happens here, on the reading task, so no interrupt does more than it
//! did; the device and the host share this path over their own links ([`midi_ports`](super::midi_ports)).
//!
//! A port's receiver starts afresh whenever what is on the port changes (its link's identity), so a SysEx half-read
//! from one connection never continues on the next. A USB port is held, not read, until the app accepts what is on it.

use core::cell::UnsafeCell;
use core::sync::atomic::{AtomicBool, Ordering};

use deluge_midi::connection::{Link, Receiver};
use deluge_midi::wire::Stamped;

use super::hosted_midi::{self, PERIPHERAL_PORT, SLOTS};
use super::midi_ports::{ComputerPort, DinPort, HostedPort};
use crate::sys::{DelugeMidiPort, DelugeMidiUmp};

/// DIN bytes read per call: the per-routine count the app has always read, kept so host goldens hold.
pub const DIN_BYTES_PER_READ: usize = 12;

/// Packets one USB-MIDI 1.0 packet can yield (a SysEx chunk and the chunk it closes).
const USB_PACKETS_PER_PACKET: usize = 2;

/// DIN's port.
const DIN_PORT: DelugeMidiPort = 0;

/// Takes up to [`DIN_BYTES_PER_READ`] bytes through `rx` while `room` packets remain, and passes each packet they
/// complete to `out`. A byte yields at most one packet, so none taken is lost. Returns how many packets went to `out`.
pub fn read_din<L: Link<Frame = u8>>(
    rx: &mut Receiver<L>,
    room: usize,
    out: impl FnMut(Stamped),
) -> usize {
    read_frames(rx, DIN_BYTES_PER_READ, room, 1, out)
}

/// Takes packets through `rx` while at least two of `room` remain, and passes each packet they yield to `out`. Returns
/// how many packets went to `out`.
pub fn read_usb<L: Link<Frame = [u8; 4]>>(
    rx: &mut Receiver<L>,
    room: usize,
    out: impl FnMut(Stamped),
) -> usize {
    read_frames(rx, usize::MAX, room, USB_PACKETS_PER_PACKET, out)
}

/// Reads up to `frames` frames, one at a time, each only while `room` has space for the `per_frame` packets it can
/// yield: a frame is taken (and stamped, on the host) only when what it completes can be passed on.
fn read_frames<L: Link>(
    rx: &mut Receiver<L>,
    frames: usize,
    room: usize,
    per_frame: usize,
    mut out: impl FnMut(Stamped),
) -> usize {
    let mut written = 0;
    for _ in 0..frames {
        if room - written < per_frame {
            break;
        }
        let read = rx.read(1, |packet| {
            out(packet);
            written += 1;
            true
        });
        if read == 0 {
            break;
        }
    }
    written
}

/// Every port's receiver.
struct Readers {
    din: Receiver<DinPort>,
    computer: Receiver<ComputerPort>,
    hosted: [Receiver<HostedPort>; SLOTS],
}

impl Readers {
    fn new() -> Self {
        Self {
            din: Receiver::new(DinPort),
            computer: Receiver::new(ComputerPort),
            hosted: core::array::from_fn(|slot| Receiver::new(HostedPort::reader(slot as u8))),
        }
    }
}

/// The receivers, made on the first read; touched only by `deluge_midi_read_ump` on the app's task.
static READERS: ReaderState<Option<Readers>> = ReaderState::new(None);

/// Reads up to `max` UMP packets from `port` into `dst`; returns how many.
///
/// # Safety
///
/// `dst` points to `max` writable `DelugeMidiUmp`s, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_midi_read_ump(
    port: DelugeMidiPort,
    dst: *mut DelugeMidiUmp,
    max: u32,
) -> u32 {
    if dst.is_null() || max == 0 {
        return 0;
    }
    // SAFETY: the caller passes `max` writable entries at `dst`.
    let dst = unsafe { core::slice::from_raw_parts_mut(dst, max as usize) };
    let mut written = 0;
    let put = |s: Stamped| {
        dst[written] = DelugeMidiUmp {
            words: s.ump.words,
            stamp: s.stamp,
        };
        written += 1;
    };
    let room = max as usize;
    READERS
        .with(|readers| {
            let readers = readers.get_or_insert_with(Readers::new);
            if port == DIN_PORT {
                return read_din(&mut readers.din, room, put);
            }
            if port == PERIPHERAL_PORT {
                // Held, not read, until the app accepts the connection
                if !hosted_midi::served(port) {
                    return 0;
                }
                return read_usb(&mut readers.computer, room, put);
            }
            let Some(slot) = hosted_midi::slot_of(port) else {
                return 0;
            };
            // Follows the host's device events first: what the app accepted is checked against the slot as it is now
            let present = HostedPort::reader(slot as u8).identity().is_some();
            if !present || !hosted_midi::served(port) {
                return 0;
            }
            read_usb(&mut readers.hosted[slot], room, put)
        })
        .unwrap_or(0) as u32
}

abi_pin!(deluge_midi_read_ump);

/// State only the reading task touches, such as a port's decoder: kept in a static without a critical section, so a
/// read never holds interrupts off. A second reader overlapping the first is refused rather than given a second
/// reference.
pub struct ReaderState<T> {
    busy: AtomicBool,
    value: UnsafeCell<T>,
}

// SAFETY: `with` hands out the one `&mut T` only while `busy` is held, so two threads never reach the value at once.
unsafe impl<T: Send> Sync for ReaderState<T> {}

impl<T> ReaderState<T> {
    pub const fn new(value: T) -> Self {
        Self {
            busy: AtomicBool::new(false),
            value: UnsafeCell::new(value),
        }
    }

    /// Runs `f` on the state; `None`, without running it, while another reader holds the state.
    pub fn with<R>(&self, f: impl FnOnce(&mut T) -> R) -> Option<R> {
        if self.busy.swap(true, Ordering::Acquire) {
            return None;
        }
        // Clears `busy` however `f` ends: a reader that panics (and unwinds, on the host) frees the state too.
        struct Release<'a>(&'a AtomicBool);
        impl Drop for Release<'_> {
            fn drop(&mut self) {
                self.0.store(false, Ordering::Release);
            }
        }
        let _release = Release(&self.busy);
        // SAFETY: `busy` was clear and is now ours, so no other reference to the value exists until it is cleared.
        Some(f(unsafe { &mut *self.value.get() }))
    }
}
