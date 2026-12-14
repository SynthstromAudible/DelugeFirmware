//! Host only: a USB-MIDI peripheral connection that specs and scenarios drive.
//!
//! The host has no USB stack, so by default it reports no USB-MIDI connection, exactly as before this seam. A test
//! attaches one with [`deluge_host_usb_midi_attach`]: the peripheral port then reads as connected, the packets the test
//! queues with [`deluge_host_usb_midi_in`] arrive on it (each call one transfer), and the packets the app sends are
//! kept for [`deluge_host_usb_midi_out_take`]. Detaching empties both and returns the host to its default.
//!
//! The port's role (`libdeluge/usb.h`) starts on the bench: no role modelled, so a computer and the hosted devices a
//! test attaches all read as connected. Setting a role models it: the computer's peripheral hides the hosted slots,
//! a host hides the computer, and coming back to the host finds each attached device again under a new generation.

use std::collections::VecDeque;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, Ordering};

use super::usb_role::{Session, role_from_c, session_for};
use crate::sys::DelugeUsbRole;

/// Bytes in one USB-MIDI 1.0 event packet.
const PACKET_BYTES: usize = 4;

static ATTACHED: AtomicBool = AtomicBool::new(false);
/// The modelled role: [`BENCH`], [`HOST`] or [`DEVICE`].
static ROLE: AtomicU8 = AtomicU8::new(BENCH);
/// No role modelled: both connections read as a test attaches them.
const BENCH: u8 = 0;
/// A host: hosted slots read, no computer.
const HOST: u8 = 1;
/// The computer's peripheral: the computer reads, no hosted slot.
const DEVICE: u8 = 2;
/// The computer's connection, numbered as the board numbers it: a new generation for each attach, and for each role
/// change that brings the computer back (the board's new device session enumerates afresh).
static LINK: Connection = Connection::new();

/// The computer's connection: its generation while one is up, 0 while none is.
struct Connection {
    /// The current connection's generation; 0 for none.
    current: AtomicU32,
    /// The last generation given; the next connection's is one more, skipping 0.
    last: AtomicU32,
}

impl Connection {
    const fn new() -> Self {
        Self {
            current: AtomicU32::new(0),
            last: AtomicU32::new(0),
        }
    }

    /// A new connection, unless one is up.
    fn start(&self) {
        if self.current.load(Ordering::Acquire) != 0 {
            return;
        }
        let mut next = self.last.load(Ordering::Relaxed).wrapping_add(1);
        if next == 0 {
            next = 1;
        }
        self.last.store(next, Ordering::Relaxed);
        self.current.store(next, Ordering::Release);
    }

    fn end(&self) {
        self.current.store(0, Ordering::Release);
    }

    fn generation(&self) -> u32 {
        self.current.load(Ordering::Acquire)
    }
}
/// Queued transfers, oldest first; each holds its packets in order.
static INPUT: Mutex<VecDeque<Vec<[u8; PACKET_BYTES]>>> = Mutex::new(VecDeque::new());
/// The bytes of the packets the app sent while attached, oldest first.
static OUTPUT: Mutex<Vec<u8>> = Mutex::new(Vec::new());

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

/// Whether a test has attached the peripheral connection.
pub fn attached() -> bool {
    ATTACHED.load(Ordering::Relaxed)
}

/// Whether a computer reads as connected: the connection is attached and the port is no host.
pub fn peripheral_live() -> bool {
    peripheral_generation() != 0
}

/// The computer's connection's generation, 0 while it reads as absent (detached, or the port a host).
pub fn peripheral_generation() -> u32 {
    if ROLE.load(Ordering::Relaxed) == HOST {
        0
    } else {
        LINK.generation()
    }
}

/// The computer's connection starts again: a new generation if it reads as there (attached, the port no host), none
/// if not.
fn reconnect() {
    LINK.end();
    if attached() && ROLE.load(Ordering::Relaxed) != HOST {
        LINK.start();
    }
}

/// Whether the modelled role is a host.
pub fn host_mode() -> bool {
    ROLE.load(Ordering::Relaxed) == HOST
}

/// Whether the hosted slots read: the port is no peripheral.
fn hosted_visible() -> bool {
    ROLE.load(Ordering::Relaxed) != DEVICE
}

/// Takes the oldest queued packet, if any.
pub fn take_packet() -> Option<[u8; PACKET_BYTES]> {
    let mut input = lock(&INPUT);
    let transfer = input.front_mut()?;
    let packet = transfer.remove(0);
    if transfer.is_empty() {
        input.pop_front();
    }
    Some(packet)
}

/// Keeps a packet the app sent.
pub fn record_sent(packet: [u8; PACKET_BYTES]) {
    lock(&OUTPUT).extend_from_slice(&packet);
}

/// Attaches (`true`) or detaches (`false`) the host's USB-MIDI peripheral connection. Either way the queued input and
/// the kept output are emptied.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_usb_midi_attach(attached: bool) {
    lock(&INPUT).clear();
    lock(&OUTPUT).clear();
    // Attaching what is attached keeps the connection, as a repeated SET_CONFIGURATION does on the board.
    if ATTACHED.swap(attached, Ordering::Relaxed) != attached {
        reconnect();
    }
}

/// The host has no USB stack to start: the bench stays as it is.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_start(_with_audio: bool, _role: DelugeUsbRole) {}

/// Models `role` at once: Auto decides by the slots (a host if any holds a device, else the computer's peripheral),
/// since the host has no clock to wait on. Computer or Devices when the port is already in that role changes nothing;
/// leaving a role drops what it served, and coming to the host finds each attached device again, as a new enumeration
/// does. Auto always decides afresh, as the board ends the session and runs the window again, even when it lands in
/// the role the port was in.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_set_role(role: DelugeUsbRole) {
    let session = session_for(role_from_c(role));
    let next = match session {
        Session::Window if endpoints::any() => HOST,
        Session::Window | Session::Device => DEVICE,
        Session::Host => HOST,
    };
    if ROLE.swap(next, Ordering::Relaxed) == next && session != Session::Window {
        return;
    }
    // The computer's connection came or went: a new one if it is back (its reader starts afresh at the new identity).
    reconnect();
    if next == HOST {
        endpoints::enumerate_again();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_is_host() -> bool {
    host_mode()
}

/// Back to the bench: no role modelled.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_usb_role_reset() {
    ROLE.store(BENCH, Ordering::Relaxed);
    reconnect();
}

/// Queues `count` 4-byte USB-MIDI 1.0 event packets at `packets` as one transfer. Ignored while detached.
///
/// # Safety
///
/// `packets` points to `count * 4` initialised bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_host_usb_midi_in(packets: *const u8, count: u32) {
    if !attached() || packets.is_null() || count == 0 {
        return;
    }
    // SAFETY: the caller passes `count` packets of initialised bytes, kept alive for the call.
    let bytes = unsafe { core::slice::from_raw_parts(packets, count as usize * PACKET_BYTES) };
    let transfer = bytes.as_chunks::<PACKET_BYTES>().0.to_vec();
    lock(&INPUT).push_back(transfer);
}

/// Moves up to `cap` bytes (whole packets) of what the app sent into `dst`, oldest first; returns how many it moved.
///
/// # Safety
///
/// `dst` points to `cap` writable bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_host_usb_midi_out_take(dst: *mut u8, cap: u32) -> u32 {
    if dst.is_null() {
        return 0;
    }
    let mut kept = lock(&OUTPUT);
    let n = kept.len().min(cap as usize / PACKET_BYTES * PACKET_BYTES);
    // SAFETY: the caller passes `cap` writable bytes.
    unsafe { core::ptr::copy_nonoverlapping(kept.as_ptr(), dst, n) };
    kept.drain(..n);
    n as u32
}

abi_pin!(
    deluge_host_usb_midi_attach,
    deluge_usb_start,
    deluge_usb_set_role,
    deluge_usb_is_host,
    deluge_host_usb_role_reset,
    deluge_host_usb_midi_in,
    deluge_host_usb_midi_out_take,
);

/// The hosted slots: devices a test plugs into the Deluge, each with its details, its queued input and what the app
/// sent it. The backend of [`hosted_midi`](super::hosted_midi) on the host.
pub mod endpoints {
    use std::collections::VecDeque;
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicU32, Ordering};

    use super::{PACKET_BYTES, lock};
    use crate::peripherals::hosted_midi::SLOTS;
    use crate::sys::DelugeMidiEndpoint;

    /// Packets a hosted device's queue holds, as the board's (the SDK's `MIDI_TX_DEPTH`): what the app sent and a
    /// test has not taken fills it.
    const ROOM: usize = 16;

    /// A plugged-in device.
    struct Endpoint {
        details: DelugeMidiEndpoint,
        /// Queued transfers, oldest first.
        input: VecDeque<Vec<[u8; PACKET_BYTES]>>,
        /// The bytes of the packets the app sent, oldest first.
        output: Vec<u8>,
    }

    static SLOTS_NOW: Mutex<[Option<Endpoint>; SLOTS]> = Mutex::new([const { None }; SLOTS]);
    /// Each slot's generation as last followed ([`generation`], [`endpoint`]): what writers see, as on the board, where
    /// only the app's reads and endpoint looks follow the host's device events.
    static FOLLOWED: [AtomicU32; SLOTS] = [const { AtomicU32::new(0) }; SLOTS];
    /// The last generation given; the next device gets the one after.
    static GENERATION: AtomicU32 = AtomicU32::new(0);

    /// `f` on `slot`'s device, while the hosted slots read (the port is no peripheral).
    fn with<T>(slot: usize, f: impl FnOnce(&mut Endpoint) -> T) -> Option<T> {
        if !super::hosted_visible() {
            return None;
        }
        lock(&SLOTS_NOW).get_mut(slot)?.as_mut().map(f)
    }

    /// Each attached device found again, as the host role's enumeration finds it: a new generation, nothing queued
    /// either way.
    pub(super) fn enumerate_again() {
        for endpoint in lock(&SLOTS_NOW).iter_mut().flatten() {
            endpoint.details.generation = GENERATION.fetch_add(1, Ordering::Relaxed) + 1;
            endpoint.input.clear();
            endpoint.output.clear();
        }
    }

    /// Notes `generation` as `slot`'s, followed.
    fn follow(slot: usize, generation: u32) -> u32 {
        if let Some(followed) = FOLLOWED.get(slot) {
            followed.store(generation, Ordering::Relaxed);
        }
        generation
    }

    /// `slot`'s device's generation, followed; 0 for an empty slot.
    pub fn generation(slot: usize) -> u32 {
        follow(slot, with(slot, |e| e.details.generation).unwrap_or(0))
    }

    /// `slot`'s device's generation as last followed, without following: for writers.
    pub fn current(slot: usize) -> u32 {
        FOLLOWED
            .get(slot)
            .map_or(0, |followed| followed.load(Ordering::Relaxed))
    }

    /// `slot`'s device's details, followed.
    pub fn endpoint(slot: usize) -> Option<DelugeMidiEndpoint> {
        let details = with(slot, |e| e.details);
        follow(slot, details.map_or(0, |d| d.generation));
        details
    }

    /// Whether `slot` still holds the device given `generation`.
    pub fn present(slot: usize, generation: u32) -> bool {
        generation != 0 && with(slot, |e| e.details.generation == generation).unwrap_or(false)
    }

    /// Packets `slot`'s device takes now; 0 unless it is the device given `generation`.
    pub fn free(slot: usize, generation: u32) -> usize {
        with(slot, |e| {
            if e.details.generation == generation {
                ROOM.saturating_sub(e.output.len() / PACKET_BYTES)
            } else {
                0
            }
        })
        .unwrap_or(0)
    }

    /// Hand `packet` to `slot`'s device; false for an empty slot or another device than the one given `generation`.
    pub fn send(slot: usize, generation: u32, packet: [u8; PACKET_BYTES]) -> bool {
        with(slot, |e| {
            let same = e.details.generation == generation;
            if same {
                e.output.extend_from_slice(&packet);
            }
            same
        })
        .unwrap_or(false)
    }

    /// The oldest packet from `slot`'s device, stamped now.
    pub fn recv(slot: usize) -> Option<([u8; PACKET_BYTES], u32)> {
        let packet = with(slot, |e| {
            let transfer = e.input.front_mut()?;
            let packet = transfer.remove(0);
            if transfer.is_empty() {
                e.input.pop_front();
            }
            Some(packet)
        })??;
        Some((packet, crate::audio::capture_stamp::now_for(0)))
    }

    /// Whether any slot holds a device, whatever the role.
    pub fn any() -> bool {
        lock(&SLOTS_NOW).iter().any(Option::is_some)
    }

    /// Plugs a device with the details at `endpoint` into `slot`, replacing any there; it gets the next generation.
    ///
    /// # Safety
    ///
    /// `endpoint` points to a valid `DelugeMidiEndpoint`, or is null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn deluge_host_usb_endpoint_attach(
        slot: u8,
        endpoint: *const DelugeMidiEndpoint,
    ) {
        if endpoint.is_null() || usize::from(slot) >= SLOTS {
            return;
        }
        // SAFETY: the caller passes a valid endpoint.
        let mut details = unsafe { *endpoint };
        details.generation = GENERATION.fetch_add(1, Ordering::Relaxed) + 1;
        lock(&SLOTS_NOW)[usize::from(slot)] = Some(Endpoint {
            details,
            input: VecDeque::new(),
            output: Vec::new(),
        });
    }

    /// Unplugs `slot`'s device.
    #[unsafe(no_mangle)]
    pub extern "C" fn deluge_host_usb_endpoint_detach(slot: u8) {
        if let Some(entry) = lock(&SLOTS_NOW).get_mut(usize::from(slot)) {
            *entry = None;
        }
    }

    /// Queues `count` packets at `packets` from `slot`'s device as one transfer. Ignored for an empty slot.
    ///
    /// # Safety
    ///
    /// `packets` points to `count * 4` initialised bytes, or is null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn deluge_host_usb_endpoint_in(slot: u8, packets: *const u8, count: u32) {
        if packets.is_null() || count == 0 {
            return;
        }
        // SAFETY: the caller passes `count` packets of initialised bytes, kept alive for the call.
        let bytes = unsafe { core::slice::from_raw_parts(packets, count as usize * PACKET_BYTES) };
        let transfer = bytes.as_chunks::<PACKET_BYTES>().0.to_vec();
        let _ = with(usize::from(slot), |e| e.input.push_back(transfer));
    }

    /// Moves up to `cap` bytes (whole packets) of what the app sent `slot`'s device into `dst`; returns how many.
    ///
    /// # Safety
    ///
    /// `dst` points to `cap` writable bytes, or is null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn deluge_host_usb_endpoint_out_take(
        slot: u8,
        dst: *mut u8,
        cap: u32,
    ) -> u32 {
        if dst.is_null() {
            return 0;
        }
        with(usize::from(slot), |e| {
            let n = e
                .output
                .len()
                .min(cap as usize / PACKET_BYTES * PACKET_BYTES);
            // SAFETY: the caller passes `cap` writable bytes.
            unsafe { core::ptr::copy_nonoverlapping(e.output.as_ptr(), dst, n) };
            e.output.drain(..n);
            n as u32
        })
        .unwrap_or(0)
    }

    abi_pin!(
        deluge_host_usb_endpoint_attach,
        deluge_host_usb_endpoint_detach,
        deluge_host_usb_endpoint_in,
        deluge_host_usb_endpoint_out_take,
    );
}
