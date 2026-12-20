//! `libdeluge/display.h` — the main OLED, over `deluge_bsp::oled`.
//!
//! The app hands a 128×48 1-bpp framebuffer to [`deluge_display_blit_oled`], which stashes it and
//! signals [`oled_render`], the sole owner of the panel. The render task streams frames over the
//! shared RSPI0 bus asynchronously, making progress whenever the app yields.
//!
//! The app's layout is the SSD1309 wire layout, `oled::FrameBuffer`'s (6 pages × 128 columns,
//! bit 0 = a page's top row), so the blit is a flat 768-byte copy.

use core::sync::atomic::{AtomicBool, Ordering};

use deluge_bsp::{oled, pic};

use crate::sys::{
    DelugeStatus, DelugeStatus_DELUGE_ERR_PARAM as DELUGE_ERR_PARAM,
    DelugeStatus_DELUGE_OK as DELUGE_OK,
};

/// The latest frame from the app, written by [`deluge_display_blit_oled`] and read by
/// [`oled_render`].
///
/// Needs no lock: both run on the same single-core cooperative executor, neither copy awaits, and
/// no ISR touches it.
static mut FRAME: [u8; oled::FRAME_BYTES] = [0; oled::FRAME_BYTES];
/// Set once the app has blitted a frame; until then the panel shows blank.
static FRAME_VALID: AtomicBool = AtomicBool::new(false);

/// Background task: the sole owner of the panel. Waits for the PIC handshake, runs the SSD1309
/// init, then streams the latest app frame on each redraw.
#[embassy_executor::task]
pub async fn oled_render() {
    // oled::init() issues PIC commands, so the baud handshake must finish first.
    pic::wait_ready().await;
    super::control::begin_oled_frame().await;
    oled::init().await;
    super::control::end_oled_frame();
    log::info!("deluge-rust: OLED initialised");

    let mut fb = oled::FrameBuffer::new();
    // Show a blank panel at once rather than power-up garbage.
    fb.fill(0x00);
    send_frame(&fb).await;

    loop {
        oled::wait_redraw().await;
        if FRAME_VALID.load(Ordering::Acquire) {
            // SAFETY: no concurrent access to FRAME (see its doc); the copy does not await.
            fb.pages
                .as_flattened_mut()
                .copy_from_slice(unsafe { &*core::ptr::addr_of!(FRAME) });
        }
        send_frame(&fb).await;
    }
}

/// Sends `fb` with the PIC UART held for the frame's chip-select handshake (see
/// `control::OLED_FRAME`).
async fn send_frame(fb: &oled::FrameBuffer) {
    super::control::begin_oled_frame().await;
    oled::send_frame(fb).await;
    super::control::end_oled_frame();
}

/// Stores a 1-bpp framebuffer of `width * height / 8` bytes (page-major) and signals the render
/// task; returns without waiting for the transfer. A frame identical to the stored one is dropped:
/// the panel already shows it, and every transfer occupies the RSPI0 bus that CV output shares.
///
/// # Safety
///
/// `pixels` must be valid for reads of `width * height / 8` bytes, or of
/// [`oled::FRAME_BYTES`] if that is fewer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_display_blit_oled(
    pixels: *const u8,
    width: u16,
    height: u16,
) -> DelugeStatus {
    let n = (width as usize * height as usize / 8).min(oled::FRAME_BYTES);
    // SAFETY: the caller passes `n` valid framebuffer bytes; FRAME is only touched
    // here and in oled_render, which cannot run concurrently with this copy.
    let src = unsafe { core::slice::from_raw_parts(pixels, n) };
    // The harness shadow takes every blit, duplicates included: a test may reset it between frames.
    #[cfg(not(target_os = "none"))]
    crate::peripherals::ui_harness::record_oled(src, width, height);
    #[cfg(all(feature = "rig-harness", target_os = "none"))]
    crate::peripherals::rig_harness::record_oled(src, width, height);
    // SAFETY: as above, nothing else touches FRAME during this copy.
    let dst = unsafe { &mut (&mut *core::ptr::addr_of_mut!(FRAME))[..n] };
    if FRAME_VALID.load(Ordering::Acquire) && *dst == *src {
        return DELUGE_OK;
    }
    dst.copy_from_slice(src);
    FRAME_VALID.store(true, Ordering::Release);
    oled::notify_redraw();
    DELUGE_OK
}

/// Blits to panel `index`. The Deluge has one panel: index 0 is [`deluge_display_blit_oled`], any
/// other index is `DELUGE_ERR_PARAM`.
///
/// # Safety
///
/// As [`deluge_display_blit_oled`].
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_display_blit_oled_n(
    index: u8,
    pixels: *const u8,
    width: u16,
    height: u16,
) -> DelugeStatus {
    if index != 0 {
        return DELUGE_ERR_PARAM;
    }
    // SAFETY: this function's own contract.
    unsafe { deluge_display_blit_oled(pixels, width, height) }
}

/// Whether panel `index` is mid-transfer. Never: a blit only stashes the frame for the render task,
/// so a new one can always be handed over.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_display_busy_n(_index: u8) -> bool {
    false
}

/// One-time display bring-up: nothing to do, since [`oled_render`] runs the panel init
/// asynchronously after the PIC handshake.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_display_init() {
    log::info!("deluge-rust: deluge_display_init (OLED init runs in oled_render task)");
}

/// Draws a framebuffer synchronously, bypassing the render task, and returns: the halt screen. A no-op until the
/// panel is initialised, and on host.
///
/// # Safety
///
/// `pixels` must be valid for reads of [`oled::FRAME_BYTES`] bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_display_draw_now(pixels: *const u8) {
    let mut fb = oled::FrameBuffer::new();
    // SAFETY: the caller passes a full-framebuffer pointer.
    unsafe {
        let src = core::slice::from_raw_parts(pixels, oled::FRAME_BYTES);
        fb.pages.as_flattened_mut().copy_from_slice(src);
    }
    // draw_blocking is a no-op until oled::init() has run (checks INITIALISED). It takes RSPI0 without the bus lock,
    // so it needs interrupts masked: a halt from a task leaves them on, and the output timer's interrupt would find the
    // lock free and clock a CV word into the selected panel (`cv_gate::try_cv_set_now`).
    critical_section::with(|_| oled::draw_blocking(&fb));
}

/// Draws a framebuffer synchronously, bypassing the render task, then blocks until the user
/// presses the select knob. On host, aborts the process instead.
///
/// The block is the point of `FREEZE_WITH_ERROR`: returning would let a failed assertion run on
/// into the corruption it guards against.
///
/// Polls the PIC receive ring directly rather than awaiting [`control`](super::control)'s queue:
/// callers are mid-assertion, and on the fault-vector path no executor is running.
///
/// # Safety
///
/// `pixels` must be valid for reads of [`oled::FRAME_BYTES`] bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_display_freeze(pixels: *const u8) {
    /// PIC byte for a select-knob press — the resume gesture.
    const PIC_SELECT_KNOB_PRESS: u8 = 175;
    /// PIC prefix byte marking the following button code as a release, not a press.
    #[cfg_attr(not(target_os = "none"), allow(dead_code))]
    const PIC_NEXT_PAD_OFF: u8 = 252;

    // The draw masks interrupts for itself only; the wait below reads the receive ring, which its DMA fills with
    // interrupts masked or not.
    // SAFETY: the caller's bound.
    unsafe { deluge_display_draw_now(pixels) };

    // The PIC's receive DMA keeps filling its ring with no interrupt or task, so polling it works
    // from a fault context. Releases carry the press's code after PIC_NEXT_PAD_OFF; skipping them
    // keeps a freeze triggered by a select press from being dismissed by its own release.
    #[cfg(target_os = "none")]
    {
        // SAFETY: a freeze runs with the thread executor blocked in this call, from an
        // interrupt-priority executor (the audio render on SGI 8) that preempted it, or from a fault
        // with interrupts masked. Either way the PIC task (suspended mid-read, holding its
        // receiver) can't read the ring meanwhile, and its `try_read` masks interrupts across its
        // update, so it can't be preempted halfway. The stolen receiver shares its read position,
        // so the bytes read here, the resume press included, don't reach the app afterwards.
        let mut pic_rx = unsafe { deluge_bsp::uart::steal_pic_rx() };
        let mut next_is_release = false;
        loop {
            // A receive error (overrun, framing) is just a lost byte here: keep waiting.
            if let Some(byte) = pic_rx.as_mut().and_then(|rx| rx.try_read().ok().flatten()) {
                if byte == PIC_NEXT_PAD_OFF {
                    next_is_release = true;
                    continue;
                }
                if byte == PIC_SELECT_KNOB_PRESS && !next_is_release {
                    return;
                }
                next_is_release = false;
            }
            core::hint::spin_loop();
        }
    }

    // Host builds have no PIC and no user; blocking would hang a batch render. The abort is what
    // makes a freeze observable: the harnesses detect it by the nonzero exit, whether or not this
    // log line is compiled in (deluge-bsp's `log` keeps `release_max_level_info`, so it is).
    #[cfg(not(target_os = "none"))]
    {
        let _ = PIC_SELECT_KNOB_PRESS;
        log::error!("deluge-rust: display freeze (assertion) — no PIC on this build, aborting");
        std::process::abort();
    }
}

abi_pin!(
    deluge_display_blit_oled,
    deluge_display_blit_oled_n,
    deluge_display_busy_n,
    deluge_display_draw_now,
    deluge_display_freeze,
    deluge_display_init,
);
