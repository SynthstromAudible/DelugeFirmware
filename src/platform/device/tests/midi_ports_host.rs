//! Tests the MIDI ports as `deluge_midi` links on the host: each port's identity follows what is on it (the computer's
//! connection, a hosted slot's device), a write for a connection the app has not accepted is dropped, and a stalled
//! port has no room.
//!
//! The host's USB stand-ins are process-wide, so every test takes [`SERIAL`] first.

use std::sync::Mutex;

use deluge_midi::connection::Link;
use deluge_platform_device::peripherals::hosted_midi::{
    PERIPHERAL_PORT, deluge_midi_endpoint_accept, host_port,
};
use deluge_platform_device::peripherals::midi_ports::{
    ComputerPort, DinPort, HostedPort, deluge_host_midi_out_stall,
};
use deluge_platform_device::peripherals::usb_midi_host::endpoints::{
    self, deluge_host_usb_endpoint_attach, deluge_host_usb_endpoint_detach,
};
use deluge_platform_device::peripherals::usb_midi_host::{
    deluge_host_usb_midi_attach, deluge_host_usb_midi_out_take, peripheral_generation,
};
use deluge_platform_device::sys::DelugeMidiEndpoint;

static SERIAL: Mutex<()> = Mutex::new(());

fn serial() -> std::sync::MutexGuard<'static, ()> {
    SERIAL.lock().unwrap_or_else(|e| e.into_inner())
}

fn sent_to_computer() -> Vec<u8> {
    let mut out = [0u8; 64];
    // SAFETY: `out` holds 64 writable bytes.
    let n = unsafe { deluge_host_usb_midi_out_take(out.as_mut_ptr(), out.len() as u32) };
    out[..n as usize].to_vec()
}

fn device() -> DelugeMidiEndpoint {
    DelugeMidiEndpoint {
        generation: 0,
        vendor_id: 0x1234,
        product_id: 0x5678,
        cables_from_device: 1,
        cables_to_device: 1,
        kind: 0,
        name: [0; 33],
        cable_names: [[0; 17]; 16],
    }
}

const NOTE_ON: [u8; 4] = [0x09, 0x90, 0x3C, 0x40];

/// Attaches a device in `slot` and accepts it as the app does: its endpoint read (which follows the host's events),
/// then accepted under its generation. Returns the generation.
fn accept_device(slot: u8) -> u32 {
    let details = device();
    // SAFETY: `details` is a valid endpoint for the call.
    unsafe { deluge_host_usb_endpoint_attach(slot, &details) };
    let generation = endpoints::generation(usize::from(slot));
    deluge_midi_endpoint_accept(host_port(slot), generation);
    generation
}

#[test]
fn computer_identity_follows_the_accepted_connection() {
    let _serial = serial();
    deluge_host_usb_midi_attach(true);
    let first = peripheral_generation();
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, first);
    let accepted = ComputerPort.identity();
    assert!(accepted.is_some());
    deluge_host_usb_midi_attach(false);
    assert_eq!(ComputerPort.identity(), None);
    deluge_host_usb_midi_attach(true);
    let second = peripheral_generation();
    assert_ne!(second, first);
    assert_eq!(ComputerPort.identity(), None, "not accepted yet");
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, second);
    assert!(ComputerPort.identity().is_some());
    assert_ne!(ComputerPort.identity(), accepted);
    deluge_host_usb_midi_attach(false);
}

#[test]
fn an_unaccepted_computer_connection_has_no_identity() {
    let _serial = serial();
    deluge_host_usb_midi_attach(true);
    let generation = peripheral_generation();
    assert_eq!(ComputerPort.identity(), None);
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, generation);
    assert!(ComputerPort.identity().is_some());
    // The app lets it go, then takes it back: two connections as far as the port's halves are concerned
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, 0);
    assert_eq!(ComputerPort.identity(), None);
    deluge_host_usb_midi_attach(false);
}

#[test]
fn taking_a_connection_back_is_a_new_identity() {
    let _serial = serial();
    deluge_host_usb_midi_attach(true);
    let generation = peripheral_generation();
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, generation);
    let first = ComputerPort.identity();
    // Let go and taken back between two looks: the halves must still start afresh
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, 0);
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, generation);
    let second = ComputerPort.identity();
    assert!(first.is_some() && second.is_some());
    assert_ne!(first, second);
    deluge_host_usb_midi_attach(false);
}

#[test]
fn computer_send_drops_until_accepted() {
    let _serial = serial();
    deluge_host_usb_midi_attach(true);
    let generation = peripheral_generation();
    let mut port = ComputerPort;
    assert!(port.send(NOTE_ON));
    assert_eq!(sent_to_computer(), Vec::<u8>::new());
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, generation);
    assert!(port.send(NOTE_ON));
    assert_eq!(sent_to_computer(), NOTE_ON.to_vec());
    deluge_host_usb_midi_attach(false);
}

#[test]
fn hosted_identity_follows_the_accepted_device() {
    let _serial = serial();
    let details = device();
    // SAFETY: `details` is a valid endpoint for the call.
    unsafe { deluge_host_usb_endpoint_attach(0, &details) };
    let reader = HostedPort::reader(0);
    let writer = HostedPort::writer(0);
    assert_eq!(reader.identity(), None, "not accepted yet");
    let generation = endpoints::generation(0);
    deluge_midi_endpoint_accept(host_port(0), generation);
    assert!(reader.identity().is_some());
    assert_eq!(writer.identity(), reader.identity());
    deluge_host_usb_endpoint_detach(0);
    assert_eq!(reader.identity(), None);
    assert_eq!(writer.identity(), None);
}

#[test]
fn a_hosted_slot_is_seen_by_writers_only_once_followed() {
    let _serial = serial();
    let details = device();
    // SAFETY: `details` is a valid endpoint for the call.
    unsafe { deluge_host_usb_endpoint_attach(3, &details) };
    // As on the board: the slots as last followed, which only the app's reads and endpoint looks do
    assert_eq!(endpoints::current(3), 0);
    let generation = endpoints::generation(3);
    assert_ne!(generation, 0);
    assert_eq!(endpoints::current(3), generation);
    deluge_host_usb_endpoint_detach(3);
    assert_eq!(endpoints::generation(3), 0);
}

#[test]
fn a_replaced_hosted_device_is_a_new_identity() {
    let _serial = serial();
    let first = accept_device(4);
    let writer = HostedPort::writer(4);
    let accepted = writer.identity();
    assert!(accepted.is_some());
    let second = accept_device(4);
    assert_ne!(second, first);
    assert!(writer.identity().is_some());
    assert_ne!(writer.identity(), accepted);
    deluge_host_usb_endpoint_detach(4);
}

#[test]
fn din_stall_leaves_no_room() {
    let _serial = serial();
    deluge_host_midi_out_stall(0, true);
    assert_eq!(DinPort.free(), 0);
    deluge_host_midi_out_stall(0, false);
    assert!(DinPort.free() > 0);
}

#[test]
fn computer_stall_leaves_no_room() {
    let _serial = serial();
    deluge_host_midi_out_stall(1, true);
    assert_eq!(ComputerPort.free(), 0);
    deluge_host_midi_out_stall(1, false);
    assert!(ComputerPort.free() > 0);
}

#[test]
fn a_departed_hosted_device_leaves_the_writer_without_identity() {
    let _serial = serial();
    accept_device(5);
    let writer = HostedPort::writer(5);
    assert!(writer.identity().is_some());
    // Another device takes the slot; the app has not looked yet, so the writer still sees the first, now gone
    let details = device();
    // SAFETY: `details` is a valid endpoint for the call.
    unsafe { deluge_host_usb_endpoint_attach(5, &details) };
    assert_eq!(writer.identity(), None);
    deluge_host_usb_endpoint_detach(5);
}
