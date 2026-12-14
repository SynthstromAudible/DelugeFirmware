//! The computer the Deluge is plugged into, as an endpoint: each connection (from the computer's SET_CONFIGURATION
//! until it deconfigures, resets the bus, the cable is pulled or the device session ends) gets a generation of its own,
//! so the app sees a computer that went and came back between two looks as a new connection. A connection that ends
//! takes the MIDI class's queued packets with it, so nothing one computer was sent, or sent, reaches the next.

use core::sync::atomic::{AtomicU32, Ordering};

/// What the bus tells the Deluge's USB device, as embassy-usb's handler calls report it.
#[derive(Clone, Copy, Debug)]
pub(crate) enum BusEvent {
    /// SET_CONFIGURATION with a configuration (`true`) or with none.
    Configured(bool),
    /// A bus reset.
    Reset,
    /// The bus powered (`true`) or lost power: the cable pulled.
    Enabled(bool),
}

/// The names of the Deluge's USB-MIDI ports, as a computer sees them: cable 0, 1, then 2 (for tools: SysEx only).
pub(crate) const PORT_NAMES: [&str; 3] = ["Deluge MIDI", "Deluge MPE", "Deluge SysEx"];

/// The computer's connection: its generation while one is configured, 0 while none is.
pub(crate) struct ComputerLink {
    /// The current connection's generation; 0 for none.
    current: AtomicU32,
    /// The last generation given; the next connection's is one more, skipping 0.
    last: AtomicU32,
}

impl ComputerLink {
    pub(crate) const fn new() -> Self {
        Self {
            current: AtomicU32::new(0),
            last: AtomicU32::new(0),
        }
    }

    /// A link whose next connection gets `next`.
    #[cfg(test)]
    pub(crate) const fn starting_at(next: u32) -> Self {
        Self {
            current: AtomicU32::new(0),
            last: AtomicU32::new(next.wrapping_sub(1)),
        }
    }

    /// The computer configured the Deluge (`true`, a new connection unless one is current) or deconfigured it.
    pub(crate) fn configured(&self, on: bool) {
        if !on {
            self.end();
            return;
        }
        if self.current.load(Ordering::Acquire) != 0 {
            return;
        }
        let mut next = self.last.load(Ordering::Relaxed).wrapping_add(1);
        if next == 0 {
            next = 1;
        }
        self.last.store(next, Ordering::Relaxed);
        self.current.store(next, Ordering::Release);
    }

    /// No connection: the bus reset, or the device session ended.
    pub(crate) fn end(&self) {
        self.current.store(0, Ordering::Release);
    }

    /// Follow a bus event. One that ends the connection also empties `queues` (the MIDI class's packets each way):
    /// what was queued for it, or arrived from it unread, belongs to no later connection. The class's endpoints are
    /// disabled at every such event, so the next connection's packets only arrive after it.
    pub(crate) fn on_bus(&self, event: BusEvent, queues: &usb_classes::midi_packets::PacketQueues) {
        match event {
            BusEvent::Configured(true) => self.configured(true),
            BusEvent::Enabled(true) => {}
            BusEvent::Configured(false) | BusEvent::Reset | BusEvent::Enabled(false) => {
                self.end();
                queues.clear();
            }
        }
    }

    /// The current connection's generation, 0 for none.
    pub(crate) fn generation(&self) -> u32 {
        self.current.load(Ordering::Acquire)
    }
}

/// Fills `out` as the computer's endpoint under `generation`: no name or IDs (a computer names nothing to a device), the
/// Deluge's own ports each way.
pub(crate) fn fill_endpoint(generation: u32, out: &mut crate::sys::DelugeMidiEndpoint) {
    out.generation = generation;
    out.vendor_id = 0;
    out.product_id = 0;
    out.cables_from_device = PORT_NAMES.len() as u8;
    out.cables_to_device = PORT_NAMES.len() as u8;
    out.kind = crate::sys::DelugeMidiPortKind_DELUGE_MIDI_USB_DEVICE as u8;
    out.name = [0; 33];
    out.cable_names = [[0; 17]; 16];
    for (to, name) in out.cable_names.iter_mut().zip(PORT_NAMES) {
        for (t, b) in to.iter_mut().zip(name.bytes()) {
            *t = b as core::ffi::c_char;
        }
    }
}

/// The board's computer connection.
#[cfg_attr(not(target_os = "none"), allow(dead_code))]
pub(crate) static COMPUTER: ComputerLink = ComputerLink::new();

/// Tells [`COMPUTER`] when the computer configures the Deluge, deconfigures it, resets the bus or the cable is pulled
/// (embassy-usb reports that as `enabled(false)` alone); registered beside the MIDI class's handler for each device
/// session.
#[cfg(target_os = "none")]
pub(crate) struct ComputerHandler;

#[cfg(target_os = "none")]
impl embassy_usb::Handler for ComputerHandler {
    fn configured(&mut self, configured: bool) {
        COMPUTER.on_bus(
            BusEvent::Configured(configured),
            usb_classes::midi::DEFAULT_STATE.packets(),
        );
    }

    fn reset(&mut self) {
        COMPUTER.on_bus(BusEvent::Reset, usb_classes::midi::DEFAULT_STATE.packets());
    }

    fn enabled(&mut self, enabled: bool) {
        COMPUTER.on_bus(
            BusEvent::Enabled(enabled),
            usb_classes::midi::DEFAULT_STATE.packets(),
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn port_names_end_with_the_sysex_port() {
        assert_eq!(PORT_NAMES, ["Deluge MIDI", "Deluge MPE", "Deluge SysEx"]);
    }

    fn queues_holding_one_each_way() -> usb_classes::midi_packets::PacketQueues {
        let queues = usb_classes::midi_packets::PacketQueues::new();
        queues.use_packets();
        assert!(queues.try_send_packet_to_host([0x09, 0x90, 0x3C, 0x40]));
        queues
    }

    #[test]
    fn an_unplug_ends_the_connection_and_drops_its_queued_packets() {
        let link = ComputerLink::new();
        let queues = queues_holding_one_each_way();
        link.on_bus(BusEvent::Configured(true), &queues);
        link.on_bus(BusEvent::Enabled(false), &queues);
        assert_eq!(link.generation(), 0);
        assert_eq!(queues.tx_packet_pending(), 0);
    }

    #[test]
    fn a_bus_reset_or_deconfigure_drops_the_queued_packets() {
        for event in [BusEvent::Reset, BusEvent::Configured(false)] {
            let link = ComputerLink::new();
            let queues = queues_holding_one_each_way();
            link.on_bus(BusEvent::Configured(true), &queues);
            link.on_bus(event, &queues);
            assert_eq!(link.generation(), 0);
            assert_eq!(queues.tx_packet_pending(), 0);
        }
    }

    #[test]
    fn configuring_or_powering_keeps_what_is_queued() {
        let link = ComputerLink::new();
        let queues = queues_holding_one_each_way();
        link.on_bus(BusEvent::Enabled(true), &queues);
        link.on_bus(BusEvent::Configured(true), &queues);
        assert_ne!(link.generation(), 0);
        assert_eq!(queues.tx_packet_pending(), 1);
    }

    #[test]
    fn each_configure_is_a_new_connection() {
        let link = ComputerLink::new();
        assert_eq!(link.generation(), 0);
        link.configured(true);
        let first = link.generation();
        assert_ne!(first, 0);
        link.configured(true); // a repeated SET_CONFIGURATION is the same connection
        assert_eq!(link.generation(), first);
        link.configured(false);
        assert_eq!(link.generation(), 0);
        link.configured(true);
        assert_eq!(link.generation(), first + 1);
    }

    #[test]
    fn a_reset_or_the_session_end_is_no_connection() {
        let link = ComputerLink::new();
        link.configured(true);
        link.end();
        assert_eq!(link.generation(), 0);
    }

    #[test]
    fn generations_skip_zero_when_they_wrap() {
        let link = ComputerLink::starting_at(u32::MAX);
        link.configured(true);
        assert_eq!(link.generation(), u32::MAX);
        link.end();
        link.configured(true);
        assert_eq!(link.generation(), 1);
    }
}
