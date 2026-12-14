//! `libdeluge/timed_output.h`'s functions, on the device's or the host's service.

#[cfg(target_os = "none")]
use super::device::service;
#[cfg(not(target_os = "none"))]
use super::host::service;

use super::core;
use crate::peripherals::hosted_midi;
use crate::sys::{DelugeMidiPort, DelugeOutStats, DelugeUmpPacket};
use deluge_midi_wire::Ump;

/// `midi_io.h`'s DIN port.
const DIN_PORT: DelugeMidiPort = 0;
/// The USB peripheral port: the single connection to a computer.
const USB_PERIPHERAL_PORT: DelugeMidiPort = crate::peripherals::hosted_midi::PERIPHERAL_PORT;

/// The computer's connection changed: what was queued or half-sent for the last one is dropped.
pub(crate) fn forget_usb() {
    service(|s| s.reset_usb_encoder());
}

/// The service's queue for `port`, or `None` for a port with nothing behind it, or a connection the app hasn't
/// accepted.
fn queue(port: DelugeMidiPort) -> Option<usize> {
    match port {
        DIN_PORT => Some(core::DIN),
        USB_PERIPHERAL_PORT if usb_connected() && crate::peripherals::hosted_midi::served(port) => {
            Some(core::USB)
        }
        _ => None,
    }
}

#[cfg(target_os = "none")]
use super::device::display_stats;

/// The host has no display bus to share.
#[cfg(not(target_os = "none"))]
fn display_stats() -> (u32, u32) {
    (0, 0)
}

#[cfg(target_os = "none")]
fn usb_connected() -> bool {
    usb_classes::midi::session().is_some()
}

/// The host's USB-MIDI is the test seam: connected while a test has it attached and the controller is no host.
#[cfg(not(target_os = "none"))]
fn usb_connected() -> bool {
    crate::peripherals::usb_midi_host::peripheral_live()
}

// The app's packets are read as `Ump`s in place.
const _: () = assert!(
    ::core::mem::size_of::<DelugeUmpPacket>() == ::core::mem::size_of::<Ump>()
        && ::core::mem::align_of::<DelugeUmpPacket>() == ::core::mem::align_of::<Ump>()
);

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_write_ump(
    port: DelugeMidiPort,
    packets: *const DelugeUmpPacket,
    count: u32,
    stamp: u32,
) -> bool {
    if let Some(slot) = hosted_midi::slot_of(port) {
        if packets.is_null() || count == 0 {
            return false;
        }
        // SAFETY: as below.
        let packets =
            unsafe { ::core::slice::from_raw_parts(packets.cast::<Ump>(), count as usize) };
        return hosted_midi::write(slot, packets);
    }
    let Some(q) = queue(port) else {
        if port == USB_PERIPHERAL_PORT {
            // The computer went: whatever SysEx was in progress will never be finished.
            service(|s| s.reset_usb_encoder());
        }
        return false;
    };
    if packets.is_null() || count == 0 {
        return false;
    }
    // SAFETY: the app passes `count` valid packets; `Ump` is `repr(transparent)` over the same
    // four words (size and alignment asserted above).
    let packets = unsafe { ::core::slice::from_raw_parts(packets.cast::<Ump>(), count as usize) };
    service(|s| s.push_ump(q, packets, stamp))
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_write_room(port: DelugeMidiPort) -> u32 {
    if let Some(slot) = hosted_midi::slot_of(port) {
        return hosted_midi::room(slot);
    }
    queue(port).map_or(0, |q| service(|s| s.ump_room(q)) as u32)
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_out_cv_at(channel: u8, value: u16, stamp: u32) -> bool {
    service(|s| s.push_cv(channel as usize, value, stamp))
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_out_gate_at(channel: u8, level: bool, stamp: u32) -> bool {
    service(|s| s.push_gate(channel as usize, level, stamp))
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_out_gate_now(channel: u8, level: bool) -> bool {
    service(|s| s.gate_now(channel as usize, level))
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_out_stats(out: *mut DelugeOutStats) {
    if out.is_null() {
        return;
    }
    let stats = service(|s| s.stats());
    let (display_deferred, display_forced) = display_stats();
    // SAFETY: the app passes a valid out-pointer.
    unsafe {
        *out = DelugeOutStats {
            late: stats.late,
            dropped: stats.dropped,
            cv_late: stats.cv_late,
            display_deferred,
            display_forced,
        };
    }
}

abi_pin!(
    deluge_out_cv_at,
    deluge_out_gate_at,
    deluge_out_gate_now,
    deluge_out_stats,
    deluge_midi_write_ump,
    deluge_midi_write_room,
);
