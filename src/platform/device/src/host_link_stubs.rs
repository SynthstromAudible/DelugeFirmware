//! The host app's stand-ins for the peripheral C ABI (`audio_io.h`, `midi_io.h`, `cv_gate.h`,
//! `signals.h`, `usb_audio.h`), which the device-only peripheral modules provide on the target.
//!
//! The host has no peripherals, so most are inert, with return values chosen so the app idles
//! rather than wedges. The exceptions: DIN input reads the note script a scenario arms
//! (`audio::host`), under `sim` DIN MIDI in and out go through the simulator's queues, DIN out
//! with no simulator panel is kept for host specs to take (`deluge_host_midi_out_take`), and the
//! trigger clock keeps its handler for the harness to fire. `deluge_midi_port_count` returns 0,
//! so the app's per-port loops touch no MIDI I/O.
#![allow(unused_variables, non_snake_case)]
use crate::sys::{
    DelugeMidiPort, DelugeSignal, DelugeStatus, DelugeStatus_DELUGE_OK as DELUGE_OK,
    DelugeStereoSample, DelugeUsbHostEvent,
    DelugeUsbHostEvent_DELUGE_USB_HOST_NONE as USB_HOST_NONE,
};

/// DIN bytes written while no simulator panel takes them (host specs), oldest first; drained by
/// `deluge_host_midi_out_take`.
static HOST_MIDI_OUT: std::sync::Mutex<Vec<u8>> = std::sync::Mutex::new(Vec::new());

macro_rules! stub_log {
    ($n:literal) => {{
        static L: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);
        if !L.swap(true, core::sync::atomic::Ordering::Relaxed) {
            log::info!(concat!("host stub: ", $n));
        }
    }};
}

// ── audio_io.h ─────────────────────────────────────────────────────────────
// The rendering half is real, in `audio::host`; these have no DMA ring to act on.

#[unsafe(no_mangle)]
pub extern "C" fn deluge_audio_start() -> DelugeStatus {
    stub_log!("deluge_audio_start");
    DELUGE_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_audio_input_resync() {
    stub_log!("deluge_audio_input_resync");
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_audio_stamp_to_render_offset(stamp: u32) -> u32 {
    stub_log!("deluge_audio_stamp_to_render_offset");
    0
}

/// The host's play position, as its output service reads it.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_audio_play_stamp() -> u32 {
    crate::audio::capture_stamp::stamp_for_offset(crate::audio::host::play_frame(), 0)
}

/// The host's render cursor counts the timeline: the block being rendered starts at it.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_audio_render_offset_to_stamp(offset_frames: u32) -> u32 {
    crate::audio::capture_stamp::stamp_for_offset(
        crate::audio::host::timeline_frame(),
        offset_frames,
    )
}

// ── cv_gate.h ──────────────────────────────────────────────────────────────

#[unsafe(no_mangle)]
pub extern "C" fn deluge_cv_init(display_shares_spi: bool) {
    stub_log!("deluge_cv_init");
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_gate_init() {
    stub_log!("deluge_gate_init");
}

/// The app's trigger-clock handler, or 0 for none.
static TRIGGER_HANDLER: core::sync::atomic::AtomicUsize = core::sync::atomic::AtomicUsize::new(0);

#[unsafe(no_mangle)]
pub extern "C" fn deluge_trigger_clock_set_handler(handler: crate::sys::DelugeTriggerClockHandler) {
    TRIGGER_HANDLER.store(
        handler.map_or(0, |f| f as usize),
        core::sync::atomic::Ordering::Relaxed,
    );
}

/// Delivers one trigger-clock edge to the installed handler, for host harnesses.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_trigger_clock_host_edge(stamp: u64) {
    let h = TRIGGER_HANDLER.load(core::sync::atomic::Ordering::Relaxed);
    if h != 0 {
        // SAFETY: h was stored from a valid DelugeTriggerClockHandler by the setter above.
        let f: unsafe extern "C" fn(u64) = unsafe { core::mem::transmute(h) };
        // SAFETY: the app's handler takes any stamp.
        unsafe { f(stamp) };
    }
}

// ── midi_io.h (+ signals.h's MIDI/gate output timer) ──────────────────────────

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_init() {
    stub_log!("deluge_midi_init");
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_port_count() -> u8 {
    // DIN plus six USB-MIDI device slots, as on the device, while a test has attached USB-MIDI.
    if crate::peripherals::usb_midi_host::attached() {
        7
    } else {
        0
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_port(_controller: u8, device: u8) -> DelugeMidiPort {
    // As on the device: the slots follow DIN. The app asks once at boot, before a test can attach USB-MIDI, and a
    // detached port reads and sends nothing.
    1 + device
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_read_timed(
    port: DelugeMidiPort,
    dst: *mut u8,
    max: u32,
    arrival_ticks: *mut u32,
) -> u32 {
    use crate::peripherals::usb_midi_host;
    // One queued transfer per read, as the device's transfer reader returns; what does not fit waits.
    if port != 1 || !usb_midi_host::attached() || dst.is_null() {
        return 0;
    }
    let Some(mut transfer) = usb_midi_host::take_transfer() else {
        return 0;
    };
    let fit = transfer.len().min(max as usize / 4);
    let rest = transfer.split_off(fit);
    usb_midi_host::put_back(rest);
    // SAFETY: the app provides `max` writable bytes at `dst`.
    let dst = unsafe { core::slice::from_raw_parts_mut(dst, fit * 4) };
    for (d, p) in dst.as_chunks_mut::<4>().0.iter_mut().zip(&transfer) {
        *d = *p;
    }
    if !arrival_ticks.is_null() {
        // SAFETY: the app passes a valid out-pointer when non-null.
        unsafe { *arrival_ticks = crate::audio::capture_stamp::now_for(0) };
    }
    (fit * 4) as u32
}

/// The host's decoders, one per input: DIN, and the attachable USB-MIDI connection.
static HOST_DECODERS: crate::peripherals::midi_read::ReaderState<(
    deluge_midi_wire::DinDecoder,
    deluge_midi_wire::UsbDecoder,
)> = crate::peripherals::midi_read::ReaderState::new((
    deluge_midi_wire::DinDecoder::new(),
    deluge_midi_wire::UsbDecoder::new(),
));

/// The next host DIN input byte: a scenario's note script, then a UI script's queued input, else (under `sim`) the
/// simulator's MIDI input.
fn host_din_next() -> Option<u8> {
    let next =
        crate::audio::host::din_script_read().or_else(crate::peripherals::ui_harness::midi_in_pop);
    #[cfg(feature = "sim")]
    let next = next.or_else(|| crate::sim_panel::panel().and_then(|panel| panel.pop_midi_in()));
    next
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_read_ump(
    port: DelugeMidiPort,
    dst: *mut crate::sys::DelugeMidiUmp,
    max: u32,
) -> u32 {
    use crate::peripherals::{midi_read, usb_midi_host};
    if dst.is_null() || max == 0 {
        return 0;
    }
    // SAFETY: the app passes `max` writable entries at `dst`.
    let dst = unsafe { core::slice::from_raw_parts_mut(dst, max as usize) };
    let mut written = 0;
    let put = |s: deluge_midi_wire::Stamped| {
        dst[written] = crate::sys::DelugeMidiUmp {
            words: s.ump.words,
            stamp: s.stamp,
        };
        written += 1;
    };
    let now = || crate::audio::capture_stamp::now_for(0);
    HOST_DECODERS
        .with(|(din, usb)| match port {
            0 => midi_read::read_din(
                din,
                max as usize,
                || host_din_next().map(|b| (b, now())),
                put,
            ),
            1 => {
                if usb_midi_host::take_decoder_reset() {
                    *usb = deluge_midi_wire::UsbDecoder::new();
                }
                if !usb_midi_host::attached() {
                    return 0;
                }
                midi_read::read_usb(
                    usb,
                    max as usize,
                    || usb_midi_host::take_packet().map(|p| (p, now())),
                    put,
                )
            }
            _ => 0,
        })
        .unwrap_or(0) as u32
}

/// Sends DIN bytes on the host: to the simulator's MIDI out under `sim` when a panel is up, else
/// kept for specs to take.
pub(crate) fn host_din_write(bytes: &[u8]) {
    #[cfg(feature = "sim")]
    if let Some(panel) = crate::sim_panel::panel() {
        panel.push_midi_out(bytes);
        return;
    }
    HOST_MIDI_OUT
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .extend_from_slice(bytes);
}

/// Moves up to `cap` of the kept DIN bytes into `dst`, oldest first; returns how many it moved.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_midi_out_take(dst: *mut u8, cap: u32) -> u32 {
    let mut kept = HOST_MIDI_OUT.lock().unwrap_or_else(|e| e.into_inner());
    let n = kept.len().min(cap as usize);
    // SAFETY: the caller passes `cap` writable bytes.
    unsafe { core::ptr::copy_nonoverlapping(kept.as_ptr(), dst, n) };
    kept.drain(..n);
    n as u32
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_din_read_timed(byte: *mut u8, arrival_stamp: *mut u32) -> bool {
    // A scenario's note script, then a UI script's queued input, else (under `sim`) the simulator's MIDI input.
    let script =
        crate::audio::host::din_script_read().or_else(crate::peripherals::ui_harness::midi_in_pop);
    #[cfg(feature = "sim")]
    let script = script.or_else(|| crate::sim_panel::panel().and_then(|panel| panel.pop_midi_in()));
    let Some(b) = script else {
        return false;
    };
    // SAFETY: the app passes valid out-pointers; `arrival_stamp` may be null.
    unsafe {
        *byte = b;
        if !arrival_stamp.is_null() {
            *arrival_stamp = crate::audio::capture_stamp::now_for(0);
        }
    }
    true
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_service() {
    stub_log!("deluge_midi_service");
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_is_host() -> bool {
    stub_log!("deluge_midi_usb_is_host");
    false
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_usb_peripheral_connected() -> bool {
    crate::peripherals::usb_midi_host::attached()
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_midi_poll_usb_host_event() -> DelugeUsbHostEvent {
    stub_log!("deluge_midi_poll_usb_host_event");
    USB_HOST_NONE
}

// ── signals.h ──────────────────────────────────────────────────────────────

#[unsafe(no_mangle)]
pub extern "C" fn deluge_signal_write(signal: DelugeSignal, on: bool) {
    stub_log!("deluge_signal_write");
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_signal_read(signal: DelugeSignal) -> bool {
    stub_log!("deluge_signal_read");
    // Headphones are the one input a harness plugs in (`audio::host::deluge_host_headphones`).
    signal == crate::sys::DelugeSignal_DELUGE_SIGNAL_HEADPHONE_DETECT
        && crate::audio::host::headphones()
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_battery_read_raw(out: *mut u16) -> bool {
    stub_log!("deluge_battery_read_raw");
    false
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_battery_start_conversion() {
    stub_log!("deluge_battery_start_conversion");
}

// ── usb_audio.h ────────────────────────────────────────────────────────────
// No USB device: starting it does nothing, and the audio function is absent.

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_device_start(with_audio: bool) {
    stub_log!("deluge_usb_device_start");
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_audio_present() -> bool {
    false
}

abi_pin!(
    deluge_audio_input_resync,
    deluge_audio_stamp_to_render_offset,
    deluge_audio_render_offset_to_stamp,
    deluge_audio_play_stamp,
    deluge_audio_start,
    deluge_battery_read_raw,
    deluge_battery_start_conversion,
    deluge_cv_init,
    deluge_gate_init,
    deluge_midi_din_read_timed,
    deluge_midi_init,
    deluge_midi_poll_usb_host_event,
    deluge_midi_port_count,
    deluge_midi_read_timed,
    deluge_midi_read_ump,
    deluge_midi_service,
    deluge_midi_usb_is_host,
    deluge_midi_usb_peripheral_connected,
    deluge_midi_usb_port,
    deluge_signal_read,
    deluge_signal_write,
    deluge_trigger_clock_host_edge,
    deluge_trigger_clock_set_handler,
    deluge_usb_audio_present,
    deluge_usb_device_start,
);
