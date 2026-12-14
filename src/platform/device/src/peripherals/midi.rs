//! `libdeluge/midi_io.h` on the board: the ports, their count and the USB host's notices.
//! Output goes through the timed output service (`crate::timed_output`).
//!
//! Port 0 is DIN; port 1 is the USB peripheral connection (the Deluge as a device on a computer);
//! ports 2 and up are the hosted USB-MIDI slots ([`hosted_midi`](super::hosted_midi)).
//!
//! Input reaches the app as UMP packets (`deluge_midi_read_ump`, in [`midi_read`](super::midi_read)): each
//! read decodes the DIN bytes or the USB-MIDI 1.0 event packets waiting for it through its port's
//! `deluge_midi` receiver. The USB class passes whole event packets, so SysEx and cable numbers reach
//! the decoder intact.
//!
//! Arrival stamps place each input on the play timeline where it happened: a DIN byte is stamped
//! by the receive interrupt as it arrives, a USB packet when its transfer's read completed; a packet
//! carries the stamp of the input that completed it.
#![allow(non_upper_case_globals)]

use super::hosted_midi;
use crate::sys::{DelugeUsbHostEvent, DelugeUsbHostEvent_DELUGE_USB_HOST_NONE as USB_HOST_NONE};

const PORT_COUNT: u8 = hosted_midi::PORT_COUNT;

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
    deluge_midi_service,
);
