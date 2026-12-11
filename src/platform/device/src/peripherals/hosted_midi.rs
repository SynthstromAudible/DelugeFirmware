//! The hosted USB-MIDI slots' ports: a port for each device plugged into the Deluge.
//!
//! Port 0 is DIN and port 1 the computer the Deluge is plugged into (the USB peripheral); hosted slot `s` is port
//! `2 + s`, so a hosted device never shares the computer's port. What the app writes to a slot is untimed: each UMP
//! packet is encoded at once to USB-MIDI 1.0 event packets (its group the cable) and handed to the slot's device,
//! the whole write or none of it. Each slot keeps its own encoder and decoder, started afresh whenever the slot's
//! device changes (its generation), so a SysEx half-sent to or from one device never continues on the next.
//!
//! The transport behind a slot is the target's [`backend`]: the SDK's USB host on the device, the test seam
//! ([`usb_midi_host`](super::usb_midi_host)) on the host.

use core::cell::RefCell;

use deluge_midi_wire::{Stamped, Ump, UsbDecoder, UsbEncoder};

use super::midi_read::{ReaderState, read_usb};
use crate::sys::{DelugeMidiEndpoint, DelugeMidiPort};

/// DIN's port.
const DIN_PORT: DelugeMidiPort = 0;
/// The computer's port: the USB peripheral connection.
pub const PERIPHERAL_PORT: DelugeMidiPort = 1;
/// The first hosted slot's port.
const FIRST_HOSTED_PORT: DelugeMidiPort = 2;
/// Hosted slots (`MAX_NUM_USB_MIDI_DEVICES`).
pub const SLOTS: usize = 6;
/// Every port: DIN, the computer and the hosted slots.
pub const PORT_COUNT: u8 = FIRST_HOSTED_PORT + SLOTS as u8;
/// The most packets one write can encode to: a SysEx batch (the app's `SysexSender::kMaxBatch`, 8 UMP packets), whose
/// packets carry six bytes each, two USB-MIDI packets' worth.
const MAX_WRITE_PACKETS: usize = 16;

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

/// Each slot's encoder and the generation it was started for (0: none yet).
static ENCODERS: critical_section::Mutex<RefCell<[(u32, UsbEncoder); SLOTS]>> =
    critical_section::Mutex::new(RefCell::new([(0, UsbEncoder::new()); SLOTS]));

/// Each slot's decoder and the generation it was started for; touched only by the reading task.
static DECODERS: ReaderState<[(u32, UsbDecoder); SLOTS]> =
    ReaderState::new([(0, UsbDecoder::new()); SLOTS]);

/// Write `packets` to `slot`'s device, all or none: false (and nothing sent) when the slot is empty or its device
/// can't take every packet they encode to.
///
/// Called from the audio context too: it looks up only the slot's device, leaving the board's bookkeeping (devices
/// that came and went, input to sort) to the app's reads.
pub fn write(slot: usize, packets: &[Ump]) -> bool {
    critical_section::with(|cs| {
        // The device the packets are encoded for and sent to, the same one throughout
        let generation = backend::current(slot);
        if generation == 0 {
            return false;
        }
        let mut encoders = ENCODERS.borrow_ref_mut(cs);
        let (seen, encoder) = &mut encoders[slot];
        if *seen != generation {
            *seen = generation;
            *encoder = UsbEncoder::new();
        }
        let mut trial = *encoder;
        let mut out = heapless::Vec::<[u8; 4], MAX_WRITE_PACKETS>::new();
        for ump in packets {
            for packet in trial.push(ump) {
                if out.push(packet).is_err() {
                    return false;
                }
            }
        }
        if out.len() > backend::free(slot, generation) {
            return false;
        }
        for packet in out {
            // Room was checked above, and the device can't change inside this critical section.
            if !backend::send(slot, generation, packet) {
                return false;
            }
        }
        *encoder = trial;
        true
    })
}

/// Bytes of MIDI 1.0 stream `slot`'s device can take now: its free packets times three; 0 for an empty slot.
pub fn room(slot: usize) -> u32 {
    let generation = backend::current(slot);
    if generation == 0 {
        return 0;
    }
    (backend::free(slot, generation) * 3) as u32
}

/// Read up to `max` UMP packets from `slot`'s device into `put`; returns how many.
pub fn read(slot: usize, max: usize, put: impl FnMut(Stamped)) -> usize {
    let generation = backend::generation(slot);
    DECODERS
        .with(|decoders| {
            let (seen, decoder) = &mut decoders[slot];
            if *seen != generation {
                *seen = generation;
                *decoder = UsbDecoder::new();
            }
            if generation == 0 {
                return 0;
            }
            read_usb(decoder, max, || backend::recv(slot), put)
        })
        .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_peripheral_port() -> DelugeMidiPort {
    PERIPHERAL_PORT
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_host_port(slot: u8) -> DelugeMidiPort {
    host_port(slot)
}

/// Copies `slot`'s device's details to `out`; false (and `out` untouched) for an empty slot.
///
/// # Safety
///
/// `out` points to a writable `DelugeMidiEndpoint`, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_midi_usb_host_endpoint(
    slot: u8,
    out: *mut DelugeMidiEndpoint,
) -> bool {
    if usize::from(slot) >= SLOTS {
        return false;
    }
    // SAFETY: as the caller's.
    unsafe { deluge_midi_endpoint(host_port(slot), out) }
}

/// The computer's connection's generation, 0 while none is (or the port is a host).
#[cfg(target_os = "none")]
fn computer_generation() -> u32 {
    if super::usb::is_host() {
        0
    } else {
        super::usb_computer::COMPUTER.generation()
    }
}
#[cfg(not(target_os = "none"))]
fn computer_generation() -> u32 {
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
    deluge_midi_usb_peripheral_port,
    deluge_midi_usb_host_port,
    deluge_midi_usb_host_endpoint
);
