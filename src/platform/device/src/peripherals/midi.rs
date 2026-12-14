//! `libdeluge/midi_io.h` — MIDI input over `deluge_bsp::uart` (DIN) and USB-MIDI as a peripheral.
//! Output goes through the timed output service (`crate::timed_output`).
//!
//! Port 0 is DIN; port 1 is the USB peripheral connection (the Deluge as a device on a computer);
//! ports 2 and up are the hosted USB-MIDI slots ([`hosted_midi`](super::hosted_midi)).
//!
//! Input reaches the app as UMP packets (`deluge_midi_read_ump`): each read decodes the DIN bytes or
//! the USB-MIDI 1.0 event packets waiting for it through `deluge_midi_wire` (see
//! [`midi_read`](super::midi_read)). The USB class runs in packet mode (selected in
//! [`usb::usb_task`](super::usb::usb_task)), so SysEx and cable numbers reach the decoder intact.
//!
//! Arrival stamps place each input on the play timeline where it happened: a DIN byte is stamped
//! by the receive interrupt as it arrives, a USB packet when its transfer's read completed; a packet
//! carries the stamp of the input that completed it.
#![allow(non_upper_case_globals)]

use deluge_bsp::uart;
use usb_classes::midi as usb_midi;

use super::hosted_midi;
use super::midi_read::{ReaderState, read_din, read_usb};
use crate::audio::capture_stamp;
use crate::sys::{
    DelugeMidiPort, DelugeMidiUmp, DelugeUsbHostEvent,
    DelugeUsbHostEvent_DELUGE_USB_HOST_NONE as USB_HOST_NONE,
};
use deluge_midi_wire::{DinDecoder, Stamped, UsbDecoder};

/// The DIN port.
const DIN_PORT: u8 = 0;
/// The USB-MIDI peripheral port: the single connection to a computer.
const USB_PERIPHERAL_PORT: u8 = hosted_midi::PERIPHERAL_PORT;
const PORT_COUNT: u8 = hosted_midi::PORT_COUNT;

/// The Embassy tick whose low 32 bits are `low`, the latest such tick not after now: a packet's
/// tick is a recent past one.
pub(crate) fn widen_ticks(low: u32) -> u64 {
    let now = embassy_time::Instant::now().as_ticks();
    now - u64::from((now as u32).wrapping_sub(low))
}

/// The DIN and USB peripheral decoders, touched only by `deluge_midi_read_ump` on the app's task.
static DECODERS: ReaderState<(DinDecoder, UsbDecoder)> =
    ReaderState::new((DinDecoder::new(), UsbDecoder::new()));

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_read_ump(
    port: DelugeMidiPort,
    dst: *mut DelugeMidiUmp,
    max: u32,
) -> u32 {
    if dst.is_null() || max == 0 {
        return 0;
    }
    // SAFETY: the app passes `max` writable entries at `dst`.
    let dst = unsafe { core::slice::from_raw_parts_mut(dst, max as usize) };
    let mut written = 0;
    let put = |s: Stamped| {
        dst[written] = DelugeMidiUmp {
            words: s.ump.words,
            stamp: s.stamp,
        };
        written += 1;
    };
    if let Some(slot) = hosted_midi::slot_of(port) {
        return hosted_midi::read(slot, max as usize, put) as u32;
    }
    DECODERS
        .with(|(din, usb)| {
            // A new computer connection's reader starts afresh
            if port == USB_PERIPHERAL_PORT && hosted_midi::take_peripheral_decoder_reset() {
                *usb = UsbDecoder::new();
            }
            match port {
                DIN_PORT => read_din(
                    din,
                    max as usize,
                    || {
                        uart::try_read_midi_stamped()
                            .map(|(b, ticks)| (b, capture_stamp::now_for(ticks)))
                    },
                    put,
                ),
                // Each receive takes the class queue's own lock for one packet. Held, not read, until the app accepts the
                // connection.
                USB_PERIPHERAL_PORT
                    if usb_midi::session().is_some()
                        && hosted_midi::served(USB_PERIPHERAL_PORT) =>
                {
                    read_usb(
                        usb,
                        max as usize,
                        || {
                            usb_midi::try_recv_stamped_packet_from_host()
                                .map(|(p, ticks)| (p, capture_stamp::now_for(widen_ticks(ticks))))
                        },
                        put,
                    )
                }
                // Disconnected: a packet carried over from before would be read as part of the next connection's SysEx.
                USB_PERIPHERAL_PORT => {
                    *usb = UsbDecoder::new();
                    0
                }
                _ => 0,
            }
        })
        .unwrap_or(0) as u32
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_init() {
    // The runtime brings up the DIN UART and the USB device.
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_port_count() -> u8 {
    PORT_COUNT
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_service() {
    // The USB device and endpoint pumps run as their own tasks (see `usb`).
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_poll_usb_host_event() -> DelugeUsbHostEvent {
    use crate::sys::{
        DelugeUsbHostEvent_DELUGE_USB_HOST_DEVICE_NOT_RECOGNIZED as NOT_RECOGNIZED,
        DelugeUsbHostEvent_DELUGE_USB_HOST_DEVICES_MAX as DEVICES_MAX,
        DelugeUsbHostEvent_DELUGE_USB_HOST_HUB_ATTACHED as HUB_ATTACHED,
    };
    use deluge_bsp::usb::host::HostNotice;
    // A connection only decides the role at power-up; the app is told of the rest.
    while let Some(notice) = super::usb_host::next_notice() {
        match notice {
            HostNotice::Connected => continue,
            HostNotice::HubAttached => return HUB_ATTACHED,
            HostNotice::NotRecognised => return NOT_RECOGNIZED,
            HostNotice::TooMany => return DEVICES_MAX,
        }
    }
    USB_HOST_NONE
}

abi_pin!(
    deluge_midi_init,
    deluge_midi_poll_usb_host_event,
    deluge_midi_port_count,
    deluge_midi_read_ump,
    deluge_midi_service,
);
