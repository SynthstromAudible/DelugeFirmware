//! The computer the Deluge is plugged into, as an endpoint. Each connection (from the computer's SET_CONFIGURATION
//! until it deconfigures, resets the bus, the cable is pulled or the device session ends) is a session of the USB-MIDI
//! class's own (`usb_classes::midi::session`), whose number is the endpoint's generation, so the app sees a computer
//! that went and came back between two looks as a new connection. A session that ends takes the class's queued
//! packets with it, so nothing one computer was sent, or sent, reaches the next.

/// The names of the Deluge's USB-MIDI ports, as a computer sees them: cable 0, 1, then 2 (for tools: SysEx only).
pub(crate) const PORT_NAMES: [&str; 3] = ["Deluge MIDI", "Deluge MPE", "Deluge SysEx"];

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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn port_names_end_with_the_sysex_port() {
        assert_eq!(PORT_NAMES, ["Deluge MIDI", "Deluge MPE", "Deluge SysEx"]);
    }
}
