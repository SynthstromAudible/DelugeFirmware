//! The MIDI ports as `deluge_midi` links: DIN (port 0), the computer the Deluge is plugged into (port 1) and each
//! hosted slot (ports 2 and up). A [`Receiver`](deluge_midi::connection::Receiver) reads a port and a
//! [`Sender`](deluge_midi::connection::Sender) writes it; both reset their codecs when the port's identity changes, so
//! a SysEx half-sent to or from one connection never continues on the next.
//!
//! Every link stamps what it receives with its capture stamp, the play-timeline frame it arrived at, so the packets
//! the decoders complete carry it.
//!
//! What is behind each link is the target's: the board's UART, USB-MIDI class and USB host on the device; the host's
//! stand-ins ([`usb_midi_host`](super::usb_midi_host), the DIN script and output) on the host. A port the app has not
//! accepted (`deluge_midi_endpoint_accept`) is not written: what is sent for it is dropped, as for a gone one.

use deluge_midi::connection::Link;
use deluge_midi::wire::{DinDecoder, DinEncoder, UsbDecoder, UsbEncoder};

use super::hosted_midi::{self, PERIPHERAL_PORT};

#[cfg(target_os = "none")]
use super::usb_host as slots;
#[cfg(not(target_os = "none"))]
use super::usb_midi_host::endpoints as slots;

/// The Embassy tick whose low 32 bits are `low`, the latest such tick not after `now`: a packet's tick is a recent
/// past one.
pub fn widen_ticks_at(now: u64, low: u32) -> u64 {
    now - u64::from((now as u32).wrapping_sub(low))
}

/// [`widen_ticks_at`] now.
pub fn widen_ticks(low: u32) -> u64 {
    widen_ticks_at(embassy_time::Instant::now().as_ticks(), low)
}

/// DIN: always there; its room is the UART's.
#[derive(Clone, Copy, Debug, Default)]
pub struct DinPort;

impl Link for DinPort {
    type Frame = u8;
    type Decoder = DinDecoder;
    type Encoder = DinEncoder;

    fn identity(&self) -> Option<u32> {
        Some(0)
    }
    fn decoder(&self) -> DinDecoder {
        DinDecoder::new()
    }
    fn encoder(&self) -> DinEncoder {
        DinEncoder::new()
    }
    fn try_recv(&mut self) -> Option<(u8, u32)> {
        din::recv()
    }
    fn free(&self) -> usize {
        din::free()
    }
    fn send(&mut self, frame: u8) -> bool {
        din::send(frame)
    }
    async fn wait_recv(&mut self) {}
    async fn wait_free(&mut self) {}
}

/// The computer the Deluge is plugged into: its identity is the app's acceptance of the connection
/// ([`hosted_midi::identity`]), none before it is accepted or while there is no connection. So a connection the app
/// lets go and takes back is a new one to the port's halves, and nothing is queued or decoded for one not accepted.
#[derive(Clone, Copy, Debug, Default)]
pub struct ComputerPort;

impl Link for ComputerPort {
    type Frame = [u8; 4];
    type Decoder = UsbDecoder;
    type Encoder = UsbEncoder;

    fn identity(&self) -> Option<u32> {
        hosted_midi::identity(PERIPHERAL_PORT)
    }
    fn decoder(&self) -> UsbDecoder {
        UsbDecoder::new()
    }
    fn encoder(&self) -> UsbEncoder {
        UsbEncoder::new()
    }
    fn try_recv(&mut self) -> Option<([u8; 4], u32)> {
        computer::recv()
    }
    fn free(&self) -> usize {
        computer::free()
    }
    fn send(&mut self, frame: [u8; 4]) -> bool {
        // For a connection the app hasn't accepted (one that came since): dropped, not retried.
        !hosted_midi::served(PERIPHERAL_PORT) || computer::send(frame)
    }
    async fn wait_recv(&mut self) {}
    async fn wait_free(&mut self) {}
}

/// A hosted slot: its identity is the app's acceptance of the slot's device ([`hosted_midi::identity`]), none before
/// it is accepted or while the slot is empty.
///
/// The reader's link follows the host's device events as it looks ([`HostedPort::reader`]); the writer's reads the
/// slots as last followed ([`HostedPort::writer`]), since it runs where the events must not be followed: the audio
/// context and timed output's interrupt.
#[derive(Clone, Copy, Debug)]
pub struct HostedPort {
    slot: u8,
    follow: bool,
}

impl HostedPort {
    /// The link the app's reads use.
    pub const fn reader(slot: u8) -> Self {
        Self { slot, follow: true }
    }
    /// The link timed output writes through.
    pub const fn writer(slot: u8) -> Self {
        Self {
            slot,
            follow: false,
        }
    }
    fn slot(&self) -> usize {
        usize::from(self.slot)
    }
    fn generation(&self) -> u32 {
        if self.follow {
            slots::generation(self.slot())
        } else {
            slots::current(self.slot())
        }
    }
}

impl Link for HostedPort {
    type Frame = [u8; 4];
    type Decoder = UsbDecoder;
    type Encoder = UsbEncoder;

    fn identity(&self) -> Option<u32> {
        // A reader follows the host's device events first (a writer doesn't), so the acceptance is checked against
        // the slot as the app last saw it; a device that has left since has none, followed or not
        let generation = self.generation();
        if !slots::present(self.slot(), generation) {
            return None;
        }
        hosted_midi::identity(hosted_midi::host_port(self.slot))
    }
    fn decoder(&self) -> UsbDecoder {
        UsbDecoder::new()
    }
    fn encoder(&self) -> UsbEncoder {
        UsbEncoder::new()
    }
    fn try_recv(&mut self) -> Option<([u8; 4], u32)> {
        slots::recv(self.slot())
    }
    fn free(&self) -> usize {
        slots::free(self.slot(), slots::current(self.slot()))
    }
    fn send(&mut self, frame: [u8; 4]) -> bool {
        if !hosted_midi::served(hosted_midi::host_port(self.slot)) {
            return true;
        }
        slots::send(self.slot(), slots::current(self.slot()), frame)
    }
    async fn wait_recv(&mut self) {}
    async fn wait_free(&mut self) {}
}

#[cfg(target_os = "none")]
mod din {
    use deluge_bsp::uart;

    pub(super) fn recv() -> Option<(u8, u32)> {
        uart::try_read_midi_stamped()
            .map(|(byte, ticks)| (byte, crate::audio::capture_stamp::now_for(ticks)))
    }
    pub(super) fn free() -> usize {
        uart::midi_write_space()
    }
    pub(super) fn send(byte: u8) -> bool {
        uart::try_write_midi(&[byte]) == 1
    }
}

#[cfg(target_os = "none")]
mod computer {
    use usb_classes::midi as usb_midi;

    pub(super) fn recv() -> Option<([u8; 4], u32)> {
        usb_midi::try_recv_stamped_packet_from_host().map(|(packet, ticks)| {
            (
                packet,
                crate::audio::capture_stamp::now_for(super::widen_ticks(ticks)),
            )
        })
    }
    pub(super) fn free() -> usize {
        usb_midi::tx_packet_free()
    }
    pub(super) fn send(packet: [u8; 4]) -> bool {
        usb_midi::try_send_packet_to_host(packet)
    }
}

/// The host's output stalls: while a port is stalled it has no room, so what is queued for it stays queued.
#[cfg(not(target_os = "none"))]
mod stall {
    use core::sync::atomic::{AtomicBool, Ordering};

    use crate::sys::DelugeMidiPort;

    static DIN: AtomicBool = AtomicBool::new(false);
    static COMPUTER: AtomicBool = AtomicBool::new(false);

    pub(super) fn din() -> bool {
        DIN.load(Ordering::Relaxed)
    }
    pub(super) fn computer() -> bool {
        COMPUTER.load(Ordering::Relaxed)
    }

    /// Stalls (true) or releases (false) `port`'s output: while stalled, nothing leaves its queue, so the queue fills.
    /// Port 0 is DIN, 1 the USB peripheral; other ports are ignored.
    #[unsafe(no_mangle)]
    pub extern "C" fn deluge_host_midi_out_stall(port: DelugeMidiPort, stalled: bool) {
        match port {
            0 => DIN.store(stalled, Ordering::Relaxed),
            1 => COMPUTER.store(stalled, Ordering::Relaxed),
            _ => {}
        }
    }

    abi_pin!(deluge_host_midi_out_stall);
}
#[cfg(not(target_os = "none"))]
pub use stall::deluge_host_midi_out_stall;

/// What the host takes at once: more than any queue holds, so an unstalled port never holds anything back.
#[cfg(not(target_os = "none"))]
const HOST_ROOM: usize = 4096;

#[cfg(not(target_os = "none"))]
mod din {
    use super::{HOST_ROOM, stall};

    pub(super) fn recv() -> Option<(u8, u32)> {
        next().map(|byte| (byte, crate::audio::capture_stamp::now_for(0)))
    }
    #[cfg(feature = "host_app")]
    fn next() -> Option<u8> {
        crate::host_link_stubs::host_din_next()
    }
    #[cfg(not(feature = "host_app"))]
    fn next() -> Option<u8> {
        None
    }
    pub(super) fn free() -> usize {
        if stall::din() { 0 } else { HOST_ROOM }
    }
    pub(super) fn send(byte: u8) -> bool {
        #[cfg(feature = "host_app")]
        crate::host_link_stubs::host_din_write(&[byte]);
        #[cfg(not(feature = "host_app"))]
        let _ = byte;
        true
    }
}

#[cfg(not(target_os = "none"))]
mod computer {
    use super::super::usb_midi_host;
    use super::{HOST_ROOM, stall};

    pub(super) fn recv() -> Option<([u8; 4], u32)> {
        usb_midi_host::take_packet().map(|packet| (packet, crate::audio::capture_stamp::now_for(0)))
    }
    pub(super) fn free() -> usize {
        if stall::computer() { 0 } else { HOST_ROOM }
    }
    pub(super) fn send(packet: [u8; 4]) -> bool {
        usb_midi_host::record_sent(packet);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::widen_ticks_at;

    #[test]
    fn widen_ticks_crosses_the_wrap() {
        assert_eq!(widen_ticks_at(0x1_0000_0005, 0xFFFF_FFF0), 0x0_FFFF_FFF0);
        assert_eq!(widen_ticks_at(0x1_0000_0005, 0x5), 0x1_0000_0005);
    }
}
