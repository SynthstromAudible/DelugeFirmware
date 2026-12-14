//! Tests the MIDI ports as `deluge_midi` links on the host: each port's identity follows what is on it (the computer's
//! connection, a hosted slot's device), a write for a connection the app has not accepted is dropped, and a stalled
//! port has no room.
//!
//! The host's USB stand-ins are process-wide, so every test takes [`SERIAL`] first.

use std::sync::Mutex;

use deluge_midi::connection::Link;
use deluge_platform_device::peripherals::hosted_midi::{
    PERIPHERAL_PORT, deluge_midi_endpoint_accept,
};
use deluge_platform_device::peripherals::midi_ports::{
    ComputerPort, DinPort, HostedPort, deluge_host_midi_out_stall,
};
use deluge_platform_device::peripherals::usb_midi_host::endpoints::{
    deluge_host_usb_endpoint_attach, deluge_host_usb_endpoint_detach,
};
use deluge_platform_device::peripherals::usb_midi_host::{
    deluge_host_usb_midi_attach, deluge_host_usb_midi_out_take,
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

#[test]
fn computer_identity_follows_the_generation() {
    let _serial = serial();
    deluge_host_usb_midi_attach(true);
    let first = ComputerPort.identity();
    assert_ne!(first, None);
    assert_ne!(first, Some(0));
    deluge_host_usb_midi_attach(false);
    assert_eq!(ComputerPort.identity(), None);
    deluge_host_usb_midi_attach(true);
    let second = ComputerPort.identity();
    assert_ne!(second, None);
    assert_ne!(second, first);
    deluge_host_usb_midi_attach(false);
}

#[test]
fn computer_send_drops_until_accepted() {
    let _serial = serial();
    deluge_host_usb_midi_attach(true);
    let generation = ComputerPort.identity().expect("attached");
    let mut port = ComputerPort;
    assert!(port.send(NOTE_ON));
    assert_eq!(sent_to_computer(), Vec::<u8>::new());
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, generation);
    assert!(port.send(NOTE_ON));
    assert_eq!(sent_to_computer(), NOTE_ON.to_vec());
    deluge_host_usb_midi_attach(false);
}

#[test]
fn hosted_identity_is_the_slot_generation() {
    let _serial = serial();
    let details = device();
    // SAFETY: `details` is a valid endpoint for the call.
    unsafe { deluge_host_usb_endpoint_attach(0, &details) };
    let reader = HostedPort::reader(0);
    let writer = HostedPort::writer(0);
    let identity = reader.identity();
    assert_ne!(identity, None);
    assert_eq!(writer.identity(), identity);
    deluge_host_usb_endpoint_detach(0);
    assert_eq!(reader.identity(), None);
    assert_eq!(writer.identity(), None);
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
