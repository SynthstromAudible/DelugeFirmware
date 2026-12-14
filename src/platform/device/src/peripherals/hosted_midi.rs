//! The hosted USB-MIDI slots' ports: a port for each device plugged into the Deluge.
//!
//! Port 0 is DIN and port 1 the computer the Deluge is plugged into (the USB peripheral); hosted slot `s` is port
//! `2 + s`, so a hosted device never shares the computer's port. A port is served (read and written) while what is on
//! it is the connection the app accepted. What the app writes to a slot goes through timed output, as the other ports'
//! writes do; reads go through [`midi_read`](super::midi_read). Both start afresh whenever the slot's device changes
//! (its generation), so a SysEx half-sent to or from one device never continues on the next.
//!
//! The transport behind a slot is the target's [`backend`]: the SDK's USB host on the device, the test seam
//! ([`usb_midi_host`](super::usb_midi_host)) on the host.

use core::sync::atomic::{AtomicU32, Ordering};

use crate::sys::{DelugeMidiEndpoint, DelugeMidiPort};

/// DIN's port.
const DIN_PORT: DelugeMidiPort = 0;
/// The computer's port: the USB peripheral connection.
pub const PERIPHERAL_PORT: DelugeMidiPort = 1;
/// The first hosted slot's port.
const FIRST_HOSTED_PORT: DelugeMidiPort = 2;
/// Hosted slots (`DELUGE_USB_HOST_MIDI_SLOTS`; the app's `MAX_NUM_USB_MIDI_DEVICES`).
pub const SLOTS: usize = 6;
#[cfg(target_os = "none")]
const _: () = assert!(SLOTS == crate::sys::DELUGE_USB_HOST_MIDI_SLOTS as usize);
/// Every port: DIN, the computer and the hosted slots.
pub const PORT_COUNT: u8 = FIRST_HOSTED_PORT + SLOTS as u8;

#[cfg(target_os = "none")]
use super::usb_host as backend;
#[cfg(not(target_os = "none"))]
use super::usb_midi_host::endpoints as backend;

/// Hosted slot `slot`'s port.
pub const fn host_port(slot: u8) -> DelugeMidiPort {
    FIRST_HOSTED_PORT + slot
}

/// The hosted slot behind `port`, if it is one.
pub fn slot_of(port: DelugeMidiPort) -> Option<usize> {
    let slot = usize::from(port.checked_sub(FIRST_HOSTED_PORT)?);
    (slot < SLOTS).then_some(slot)
}

/// Each port's connection the app has accepted (`deluge_midi_endpoint_accept`); 0 for none. DIN's is unused: DIN is
/// always served.
static ACCEPTED: [AtomicU32; PORT_COUNT as usize] =
    [const { AtomicU32::new(0) }; PORT_COUNT as usize];
/// Each port's acceptance: a number no other acceptance on any port has had (until 2³² of them), taken each time the app accepts a
/// connection. A port's links carry it as their identity, so a connection let go and taken back is a new one too.
static ACCEPTANCE: [AtomicU32; PORT_COUNT as usize] =
    [const { AtomicU32::new(0) }; PORT_COUNT as usize];
/// The next acceptance's number.
static NEXT_ACCEPTANCE: AtomicU32 = AtomicU32::new(1);

/// The generation of what is on `port` now (0: nothing, or not a USB port).
fn port_generation(port: DelugeMidiPort) -> u32 {
    if port == PERIPHERAL_PORT {
        computer_generation()
    } else {
        slot_of(port).map_or(0, backend::current)
    }
}

/// Whether `port` may be read and written: DIN always; a USB port while what is on it is the connection the app
/// accepted. A write made after a replug, before the app has seen it, is refused here.
pub fn served(port: DelugeMidiPort) -> bool {
    if port == DIN_PORT {
        return true;
    }
    let Some(accepted) = ACCEPTED.get(usize::from(port)) else {
        return false;
    };
    let accepted = accepted.load(Ordering::Acquire);
    accepted != 0 && accepted == port_generation(port)
}

/// `port`'s identity for its links: its acceptance while [`served`], `None` otherwise (DIN: always 0). Never follows
/// the host's device events, so it is safe in the output service's interrupt.
pub fn identity(port: DelugeMidiPort) -> Option<u32> {
    if port == DIN_PORT {
        return Some(0);
    }
    if !served(port) {
        return None;
    }
    ACCEPTANCE
        .get(usize::from(port))
        .map(|acceptance| acceptance.load(Ordering::Acquire))
}

/// The app has connected `generation` on `port` (0: nothing). From now on the port is served only while that
/// connection is on it. What was queued or half-sent for any other is gone already: every port's sender and reader
/// start afresh at its link's identity, the connection's generation. DIN, and ports past the board's, ignore it.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_endpoint_accept(port: DelugeMidiPort, generation: u32) {
    if port == DIN_PORT {
        return;
    }
    let Some(accepted) = ACCEPTED.get(usize::from(port)) else {
        return;
    };
    if accepted.load(Ordering::Acquire) == generation {
        return;
    }
    if generation != 0 {
        let number = NEXT_ACCEPTANCE.fetch_add(1, Ordering::AcqRel);
        ACCEPTANCE[usize::from(port)].store(number, Ordering::Release);
    }
    accepted.store(generation, Ordering::Release);
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_peripheral_port() -> DelugeMidiPort {
    PERIPHERAL_PORT
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_host_port(slot: u8) -> DelugeMidiPort {
    host_port(slot)
}

/// The computer's connection's generation, 0 while none is (or the port is a host): the USB-MIDI class's session.
#[cfg(target_os = "none")]
pub(crate) fn computer_generation() -> u32 {
    if super::usb::is_host() {
        0
    } else {
        usb_classes::midi::session().map_or(0, |session| session.get())
    }
}
#[cfg(not(target_os = "none"))]
pub(crate) fn computer_generation() -> u32 {
    super::usb_midi_host::peripheral_generation()
}

/// Copies what is on `port` to `out`: DIN always, the computer while it is connected, a hosted slot's device while one
/// is plugged in; false (and `out` untouched) otherwise.
///
/// # Safety
///
/// `out` points to a writable `DelugeMidiEndpoint`, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_midi_endpoint(
    port: DelugeMidiPort,
    out: *mut DelugeMidiEndpoint,
) -> bool {
    if out.is_null() {
        return false;
    }
    // SAFETY: the caller passes a writable endpoint.
    let out = unsafe { &mut *out };
    if port == DIN_PORT {
        *out = DelugeMidiEndpoint {
            generation: 1,
            vendor_id: 0,
            product_id: 0,
            cables_from_device: 1,
            cables_to_device: 1,
            kind: crate::sys::DelugeMidiPortKind_DELUGE_MIDI_DIN as u8,
            name: [0; 33],
            cable_names: [[0; 17]; 16],
        };
        return true;
    }
    if port == PERIPHERAL_PORT {
        let generation = computer_generation();
        if generation == 0 {
            return false;
        }
        super::usb_computer::fill_endpoint(generation, out);
        return true;
    }
    let Some(slot) = slot_of(port) else {
        return false;
    };
    match backend::endpoint(slot) {
        Some(endpoint) => {
            *out = endpoint;
            out.kind = crate::sys::DelugeMidiPortKind_DELUGE_MIDI_USB_HOST as u8;
            true
        }
        None => false,
    }
}

abi_pin!(
    deluge_midi_endpoint,
    deluge_midi_endpoint_accept,
    deluge_midi_usb_peripheral_port,
    deluge_midi_usb_host_port
);
