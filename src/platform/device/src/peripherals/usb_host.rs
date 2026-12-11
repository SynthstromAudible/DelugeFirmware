//! The SDK's USB host role behind the hosted MIDI slots ([`hosted_midi`](super::hosted_midi)'s backend on the
//! device). Until the board runs the host role, every slot is empty.

use crate::sys::DelugeUsbEndpoint;

/// `slot`'s device's generation; 0 for an empty slot.
pub fn generation(_slot: usize) -> u32 {
    0
}

/// `slot`'s device's details.
pub fn endpoint(_slot: usize) -> Option<DelugeUsbEndpoint> {
    None
}

/// Packets `slot`'s device takes now.
pub fn free(_slot: usize) -> usize {
    0
}

/// Hand `packet` to `slot`'s device; false for an empty slot.
pub fn send(_slot: usize, _packet: [u8; 4]) -> bool {
    false
}

/// The oldest packet from `slot`'s device, with its capture stamp.
pub fn recv(_slot: usize) -> Option<([u8; 4], u32)> {
    None
}
