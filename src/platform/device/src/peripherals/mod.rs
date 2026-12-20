//! The board's peripherals behind the libdeluge headers.

// Also on host under `host_app`: the descriptor and probe are pure logic.
#[cfg(has_app)]
pub mod board;
pub mod control;
#[cfg(target_os = "none")]
pub(crate) mod cv_gate;
pub mod display;
// Wherever the app links (the host app too, with no pads and nothing to scan): its halt hook reaches the pad report.
#[cfg(has_app)]
pub(crate) mod fault;
pub(crate) mod flash;
pub mod hosted_midi;
// Also on host: which app slot holds which hosted device is pure logic, for the host tests.
pub(crate) mod host_slots;
#[cfg(target_os = "none")]
pub(crate) mod midi;
pub mod midi_ports;
pub mod midi_read;
pub mod rig_harness;
#[cfg(target_os = "none")]
pub(crate) mod signals;
#[cfg(not(target_os = "none"))]
pub mod ui_harness;
#[cfg(target_os = "none")]
pub(crate) mod usb;
#[cfg(target_os = "none")]
pub(crate) mod usb_audio;
#[cfg(target_os = "none")]
pub(crate) mod usb_host;
#[cfg(not(target_os = "none"))]
pub mod usb_midi_host;
// Also on host: the role logic is pure, and the host model uses it.
pub(crate) mod usb_computer;
pub(crate) mod usb_role;
// Also on host: the PCM, ring and pacing logic is pure, for the host tests.
pub(crate) mod usb_audio_stream;
// Also on host: packing, packet sizes and the DMA ring reader are pure, for the host tests.
pub(crate) mod usb_streams;
pub(crate) mod usb_wire;
