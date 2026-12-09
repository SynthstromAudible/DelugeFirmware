//! The MIDI wire layer: DIN bytes and USB-MIDI 1.0 event packets to stamped Universal MIDI Packets, and back.
//!
//! Every codec here is a fixed-size state machine driven one byte or one packet at a time: no allocation, no queues,
//! no panics on any input. The caller owns every buffer. Phase 2 of the MIDI library builds and proves it; phase 3
//! wires it into the board code.
#![no_std]

#[cfg(test)]
extern crate std;

mod din;
mod encode;
mod fixed;
mod ump;
mod usb;

pub use din::DinDecoder;
pub use encode::{UsbEncoder, din_encode};
pub use fixed::FixedVec;
pub use ump::{
    Stamped, Sysex7Status, Ump, bytes_per_status, is_defined_system, kind, message_to_ump, sysex7,
    sysex7_bytes, ump_to_message,
};
pub use usb::UsbDecoder;
