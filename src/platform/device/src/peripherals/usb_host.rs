//! The SDK's USB host role behind the hosted MIDI slots ([`hosted_midi`](super::hosted_midi)'s backend on the
//! device).
//!
//! The SDK keeps its devices by USB address ([`host::midi_device`]); the app has six slots of its own. A slot is
//! given to a device when the SDK's registry first shows it (the lowest free slot) and freed when the registry no
//! longer does; each giving takes a new generation, never 0, so the app sees a device replaced in its slot even when
//! the SDK reused the address. Packets from every device arrive on one queue ([`host::try_recv_midi`]): each goes to
//! its device's slot, stamped as it is taken, and one from a device no longer present is dropped.

use core::cell::RefCell;

use deluge_bsp::usb::host::{self, DeviceId, MidiDeviceInfo};
use heapless::Deque;

use super::hosted_midi::SLOTS;
use crate::sys::DelugeMidiEndpoint;

/// Packets a slot holds between two reads: a SysEx's worth arriving between two app routines.
const INPUT_DEPTH: usize = 128;

/// An app slot's device.
struct Slot {
    id: Option<DeviceId>,
    generation: u32,
    /// Packets from the device and their capture stamps, oldest first.
    input: Deque<([u8; 4], u32), INPUT_DEPTH>,
}

struct Slots {
    slots: [Slot; SLOTS],
    /// The last generation given.
    generation: u32,
}

static SLOTS_NOW: critical_section::Mutex<RefCell<Slots>> =
    critical_section::Mutex::new(RefCell::new(Slots {
        slots: [const {
            Slot {
                id: None,
                generation: 0,
                input: Deque::new(),
            }
        }; SLOTS],
        generation: 0,
    }));

impl Slots {
    /// Follow the SDK's registry: free the slots whose device went, give a slot to each device that came.
    fn follow(&mut self) {
        for slot in &mut self.slots {
            if let Some(id) = slot.id
                && host::midi_device_id(id.slot()) != Some(id)
            {
                slot.id = None;
                slot.generation = 0;
                slot.input.clear();
            }
        }
        for address in 0..host::MIDI_SLOTS as u8 {
            let Some(id) = host::midi_device_id(address) else {
                continue;
            };
            if self.slots.iter().any(|s| s.id == Some(id)) {
                continue;
            }
            // No free slot: the device waits for one
            if let Some(slot) = self.slots.iter_mut().find(|s| s.id.is_none()) {
                self.generation = self.generation.wrapping_add(1).max(1);
                slot.id = Some(id);
                slot.generation = self.generation;
            }
        }
    }

    /// Move what arrived to its device's slot; drop what came from a device no longer in one. A device not yet given
    /// a slot (it appeared since the last [`follow`](Self::follow)) is given one first, so its first packets stay.
    fn take_input(&mut self) {
        while let Some((id, packet)) = host::try_recv_midi() {
            let stamp =
                crate::audio::capture_stamp::now_for(embassy_time::Instant::now().as_ticks());
            if !self.slots.iter().any(|s| s.id == Some(id)) {
                self.follow();
            }
            if let Some(slot) = self.slots.iter_mut().find(|s| s.id == Some(id)) {
                // A slot not read for a while keeps its oldest packets: what arrives on a full slot is dropped
                let _ = slot.input.push_back((packet, stamp));
            }
        }
    }

    fn id(&self, slot: usize) -> Option<DeviceId> {
        self.slots.get(slot)?.id
    }
}

/// `slot`'s device's generation as last followed, without following the registry or sorting input: for writers,
/// the audio context's among them.
pub fn current(slot: usize) -> u32 {
    with(|s| s.slots.get(slot).map_or(0, |slot| slot.generation))
}

/// `slot`'s device's id, if it is the one given `generation`.
fn id_of(slot: usize, generation: u32) -> Option<DeviceId> {
    with(|s| {
        s.slots
            .get(slot)
            .filter(|slot| slot.generation == generation)?
            .id
    })
}

fn with<T>(f: impl FnOnce(&mut Slots) -> T) -> T {
    critical_section::with(|cs| f(&mut SLOTS_NOW.borrow_ref_mut(cs)))
}

/// `slot`'s device's generation; 0 for an empty slot.
pub fn generation(slot: usize) -> u32 {
    with(|s| {
        s.follow();
        s.take_input();
        s.slots.get(slot).map_or(0, |slot| slot.generation)
    })
}

/// `slot`'s device's details.
pub fn endpoint(slot: usize) -> Option<DelugeMidiEndpoint> {
    let (id, generation) = with(|s| {
        s.follow();
        Some((s.id(slot)?, s.slots[slot].generation))
    })?;
    let info = host::midi_device(id.slot()).filter(|info| info.id == id)?;
    Some(details(&info, generation))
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

/// Packets `slot`'s device takes now; 0 unless it is the device given `generation`.
pub fn free(slot: usize, generation: u32) -> usize {
    id_of(slot, generation).map_or(0, |id| host::midi_handle(id).free())
}

/// Hand `packet` to `slot`'s device; false for an empty slot, another device than the one given
/// `generation`, or a full queue.
pub fn send(slot: usize, generation: u32, packet: [u8; 4]) -> bool {
    id_of(slot, generation).is_some_and(|id| host::midi_handle(id).try_send(packet).is_ok())
}

/// The oldest packet from `slot`'s device, with its capture stamp.
pub fn recv(slot: usize) -> Option<([u8; 4], u32)> {
    with(|s| {
        s.take_input();
        s.slots.get_mut(slot)?.input.pop_front()
    })
}

/// What the host saw that the app tells its user about, oldest first: `None` when nothing is left.
pub fn next_notice() -> Option<host::HostNotice> {
    host::try_next_notice()
}
