//! Host only: a USB-MIDI peripheral connection that specs and scenarios drive.
//!
//! The host has no USB stack, so by default it reports no USB-MIDI connection, exactly as before this seam. A test
//! attaches one with [`deluge_host_usb_midi_attach`]: the peripheral port then reads as connected, the packets the test
//! queues with [`deluge_host_usb_midi_in`] arrive on it (each call one transfer), and the packets the app sends are
//! kept for [`deluge_host_usb_midi_out_take`]. Detaching empties both and returns the host to its default.

use std::collections::VecDeque;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};

/// Bytes in one USB-MIDI 1.0 event packet.
const PACKET_BYTES: usize = 4;

static ATTACHED: AtomicBool = AtomicBool::new(false);
/// Set by [`deluge_host_usb_midi_host_mode`]: the controller reads as a USB host.
static HOST_MODE: AtomicBool = AtomicBool::new(false);
/// Set by every attach or detach, so the next read starts its decoder afresh.
static DECODER_RESET: AtomicBool = AtomicBool::new(false);
/// Queued transfers, oldest first; each holds its packets in order.
static INPUT: Mutex<VecDeque<Vec<[u8; PACKET_BYTES]>>> = Mutex::new(VecDeque::new());
/// The bytes of the packets the app sent while attached, oldest first.
static OUTPUT: Mutex<Vec<u8>> = Mutex::new(Vec::new());

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

/// Whether a test has attached the peripheral connection.
pub fn attached() -> bool {
    ATTACHED.load(Ordering::Relaxed)
}

/// Whether a test has put the controller in USB host mode.
pub fn host_mode() -> bool {
    HOST_MODE.load(Ordering::Relaxed)
}

/// Takes the oldest queued packet, if any.
pub fn take_packet() -> Option<[u8; PACKET_BYTES]> {
    let mut input = lock(&INPUT);
    let transfer = input.front_mut()?;
    let packet = transfer.remove(0);
    if transfer.is_empty() {
        input.pop_front();
    }
    Some(packet)
}

/// Whether an attach or detach happened since the last call, so the reader's decoder must start afresh.
pub fn take_decoder_reset() -> bool {
    DECODER_RESET.swap(false, Ordering::Relaxed)
}

/// Keeps a packet the app sent.
pub fn record_sent(packet: [u8; PACKET_BYTES]) {
    lock(&OUTPUT).extend_from_slice(&packet);
}

/// Attaches (`true`) or detaches (`false`) the host's USB-MIDI peripheral connection. Either way the queued input and
/// the kept output are emptied.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_usb_midi_attach(attached: bool) {
    lock(&INPUT).clear();
    lock(&OUTPUT).clear();
    ATTACHED.store(attached, Ordering::Relaxed);
    DECODER_RESET.store(true, Ordering::Relaxed);
}

/// Puts the controller in USB host mode (`true`) or back to peripheral mode (`false`, the default). In host mode no
/// computer reads as connected, while the attached connection's port carries what the app sends to the hosted device
/// in slot 0, which shares that port.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_usb_midi_host_mode(host: bool) {
    HOST_MODE.store(host, Ordering::Relaxed);
}

/// Queues `count` 4-byte USB-MIDI 1.0 event packets at `packets` as one transfer. Ignored while detached.
///
/// # Safety
///
/// `packets` points to `count * 4` initialised bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_host_usb_midi_in(packets: *const u8, count: u32) {
    if !attached() || packets.is_null() || count == 0 {
        return;
    }
    // SAFETY: the caller passes `count` packets of initialised bytes, kept alive for the call.
    let bytes = unsafe { core::slice::from_raw_parts(packets, count as usize * PACKET_BYTES) };
    let transfer = bytes.as_chunks::<PACKET_BYTES>().0.to_vec();
    lock(&INPUT).push_back(transfer);
}

/// Moves up to `cap` bytes (whole packets) of what the app sent into `dst`, oldest first; returns how many it moved.
///
/// # Safety
///
/// `dst` points to `cap` writable bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_host_usb_midi_out_take(dst: *mut u8, cap: u32) -> u32 {
    if dst.is_null() {
        return 0;
    }
    let mut kept = lock(&OUTPUT);
    let n = kept.len().min(cap as usize / PACKET_BYTES * PACKET_BYTES);
    // SAFETY: the caller passes `cap` writable bytes.
    unsafe { core::ptr::copy_nonoverlapping(kept.as_ptr(), dst, n) };
    kept.drain(..n);
    n as u32
}

abi_pin!(
    deluge_host_usb_midi_attach,
    deluge_host_usb_midi_host_mode,
    deluge_host_usb_midi_in,
    deluge_host_usb_midi_out_take,
);
