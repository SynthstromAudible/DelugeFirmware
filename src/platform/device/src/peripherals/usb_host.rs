//! The SDK's USB host role behind the hosted MIDI slots ([`hosted_midi`](super::hosted_midi)'s backend on the
//! device).
//!
//! The app has six slots of its own ([`HostSlots`]), which follow the SDK's device events: a device that attaches
//! takes the lowest free slot under a new generation, so the app sees a device replaced in its slot even when the
//! SDK reused its USB address; one that leaves frees its slot; lost events reconcile with the devices attached now.
//! Each device's packets wait in the SDK's queue for it, stamped as their transfer completed; they are read through
//! the device's handle, which answers nothing once the device has left.

use core::cell::RefCell;

use deluge_bsp::usb::host::{self, DeviceEvent, DeviceId, MidiDeviceInfo};

use super::host_slots::HostSlots;
use super::hosted_midi::SLOTS;
use crate::sys::DelugeMidiEndpoint;

// A device that attaches finds a slot: the host holds at most MAX_MIDI_DEVICES at once.
const _: () = assert!(SLOTS >= host::MAX_MIDI_DEVICES);

static SLOTS_NOW: critical_section::Mutex<RefCell<HostSlots<DeviceId, SLOTS>>> =
    critical_section::Mutex::new(RefCell::new(HostSlots::new()));

fn with<T>(f: impl FnOnce(&mut HostSlots<DeviceId, SLOTS>) -> T) -> T {
    critical_section::with(|cs| f(&mut SLOTS_NOW.borrow_ref_mut(cs)))
}

/// Apply the device events the SDK posted since the last look.
fn follow(slots: &mut HostSlots<DeviceId, SLOTS>) {
    while let Some(event) = host::try_next_device_event() {
        match event {
            DeviceEvent::Attached(id) => slots.on_attached(id),
            DeviceEvent::Detached(id) => slots.on_detached(id),
            DeviceEvent::Lost => slots.reconcile(&host::attached()),
        }
    }
}

/// `slot`'s device's generation as last followed, without following the events: for writers, the audio context's
/// among them.
pub fn current(slot: usize) -> u32 {
    with(|s| s.generation(slot))
}

/// `slot`'s device's generation; 0 for an empty slot.
pub fn generation(slot: usize) -> u32 {
    with(|s| {
        follow(s);
        s.generation(slot)
    })
}

/// `slot`'s device's details.
pub fn endpoint(slot: usize) -> Option<DelugeMidiEndpoint> {
    let (id, generation) = with(|s| {
        follow(s);
        Some((s.id(slot)?, s.generation(slot)))
    })?;
    Some(details(&host::info(id)?, generation))
}

/// The app's copy of `info`, the device given `generation`.
fn details(info: &MidiDeviceInfo, generation: u32) -> DelugeMidiEndpoint {
    let mut out = DelugeMidiEndpoint {
        generation,
        vendor_id: info.vendor_id,
        product_id: info.product_id,
        cables_from_device: info.cables.from_device,
        cables_to_device: info.cables.to_device,
        kind: crate::sys::DelugeMidiPortKind_DELUGE_MIDI_USB_HOST as u8,
        name: [0; 33],
        cable_names: [[0; 17]; 16],
    };
    copy_name(&mut out.name, &info.name);
    for (to, from) in out.cable_names.iter_mut().zip(&info.cable_names) {
        copy_name(to, from);
    }
    out
}

/// `name`'s bytes into `to`, NUL-terminated (the SDK's names fit, one byte short of `to`).
fn copy_name(to: &mut [core::ffi::c_char], name: &str) {
    let room = to.len() - 1;
    for (to, &byte) in to.iter_mut().zip(name.as_bytes().iter().take(room)) {
        *to = byte as core::ffi::c_char;
    }
}

/// Whether `slot` still holds the device given `generation`: false once it has left, even before the app follows.
pub fn present(slot: usize, generation: u32) -> bool {
    with(|s| s.id_of(slot, generation))
        .and_then(host::device)
        .is_some()
}

/// Packets `slot`'s device takes now; 0 unless it is the device given `generation` and still attached.
pub fn free(slot: usize, generation: u32) -> usize {
    with(|s| s.id_of(slot, generation))
        .and_then(host::device)
        .and_then(|d| d.free().ok())
        .unwrap_or(0)
}

/// Hand `packet` to `slot`'s device; false for an empty slot, another device than the one given `generation`, a
/// device that has left, or a full queue.
pub fn send(slot: usize, generation: u32, packet: [u8; 4]) -> bool {
    with(|s| s.id_of(slot, generation))
        .and_then(host::device)
        .is_some_and(|d| d.try_send(packet).is_ok())
}

/// The oldest packet from `slot`'s device, with its capture stamp.
pub fn recv(slot: usize) -> Option<([u8; 4], u32)> {
    let id = with(|s| s.id(slot))?;
    let (packet, ticks) = host::device(id)?.try_recv().ok().flatten()?;
    Some((
        packet,
        crate::audio::capture_stamp::now_for(super::midi_ports::widen_ticks(ticks)),
    ))
}

/// What the host saw that the app tells its user about, oldest first: `None` when nothing is left.
pub fn next_notice() -> Option<host::HostNotice> {
    host::try_next_notice()
}
