//! `libdeluge/timed_output.h`'s functions, on the device's or the host's service.

#[cfg(target_os = "none")]
use super::device::service;
#[cfg(not(target_os = "none"))]
use super::host::service;

use super::core::Port;
use crate::peripherals::hosted_midi;
use crate::peripherals::midi_ports::HostedPort;
use crate::sys::{DelugeMidiPort, DelugeOutStats, DelugeUmpPacket};
use deluge_midi::connection::Link;
use deluge_midi::wire::Ump;

/// `midi_io.h`'s DIN port.
const DIN_PORT: DelugeMidiPort = 0;

/// The service's port for `port`, or `None` for a port with nothing behind it, or a connection the app hasn't
/// accepted.
fn port_of(port: DelugeMidiPort) -> Option<Port> {
    if port == DIN_PORT {
        return Some(Port::Din);
    }
    if !hosted_midi::served(port) {
        return None;
    }
    if port == hosted_midi::PERIPHERAL_PORT {
        return Some(Port::Computer);
    }
    // A device that has left, before the app has seen it go, is not written to either
    hosted_midi::slot_of(port)
        .filter(|&slot| HostedPort::writer(slot as u8).identity().is_some())
        .map(Port::Hosted)
}

#[cfg(target_os = "none")]
use super::device::{display_stats, timer_fires};

/// The host has no display bus to share.
#[cfg(not(target_os = "none"))]
fn display_stats() -> (u32, u32) {
    (0, 0)
}

/// The host fires after submits and render blocks, never from a timer.
#[cfg(not(target_os = "none"))]
fn timer_fires() -> u32 {
    0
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
    let Some(port) = port_of(port) else {
        return false;
    };
    if packets.is_null() || count == 0 {
        return false;
    }
    // SAFETY: the app passes `count` valid packets; `Ump` is `repr(transparent)` over the same
    // four words (size and alignment asserted above).
    let packets = unsafe { ::core::slice::from_raw_parts(packets.cast::<Ump>(), count as usize) };
    service(|s| s.push_ump(port, packets, stamp)).is_ok()
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_write_room(port: DelugeMidiPort) -> u32 {
    port_of(port).map_or(0, |port| service(|s| s.ump_room(port)) as u32)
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
            fires: stats.fires,
            timer_fires: timer_fires(),
            fires_idle: stats.fires_idle,
            retries_cv: stats.retries_cv,
            retries_gate: stats.retries_gate,
            retries_din: stats.retries_din,
            retries_computer: stats.retries_computer,
            retries_computer_full: stats.retries_computer_full,
            retries_hosted: stats.retries_hosted,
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
