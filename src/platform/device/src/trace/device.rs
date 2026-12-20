//! The device's ring: RTT up channel 0 in uncached SRAM, written with IRQ and FIQ masked so a frame is never split by
//! another context's.

use core::cell::UnsafeCell;
use core::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

use super::writer::{Writer, heartbeat_body};

struct Ring {
    channel: Option<rtt_target::UpChannel>,
    writer: Writer,
}

struct Shared(UnsafeCell<Ring>);

// SAFETY: the ring is touched only inside `with_ring`, with IRQ and FIQ masked, on the one core.
unsafe impl Sync for Shared {}

static RING: Shared = Shared(UnsafeCell::new(Ring {
    channel: None,
    writer: Writer::new(),
}));

/// IRQ and FIQ masked until dropped, then the previous mask restored. Each asm statement is a compiler barrier.
struct Masked(u32);

impl Masked {
    fn new() -> Self {
        let cpsr: u32;
        // SAFETY: reads CPSR and masks IRQ and FIQ; Drop restores the previous mask.
        unsafe { core::arch::asm!("mrs {0}, cpsr", "cpsid if", out(reg) cpsr) };
        Self(cpsr)
    }
}

impl Drop for Masked {
    fn drop(&mut self) {
        // SAFETY: writes back the control field read in `new`: the same mode, the previous I and F bits.
        unsafe { core::arch::asm!("msr cpsr_c, {0}", in(reg) self.0) };
    }
}

/// Set while a context is inside `with_ring`. Interrupts are masked there, so the one way in while it is set is a
/// panic raised inside, whose report must not take the ring a second time.
static BUSY: AtomicBool = AtomicBool::new(false);

/// Runs @p f on the ring with interrupts masked; None, without running it, when the ring is already held.
fn with_ring<R>(f: impl FnOnce(&mut Ring) -> R) -> Option<R> {
    let _masked = Masked::new();
    if BUSY.swap(true, Ordering::Relaxed) {
        return None;
    }
    // SAFETY: interrupts are masked and BUSY was clear, so nothing else holds the ring.
    let r = f(unsafe { &mut *RING.0.get() });
    BUSY.store(false, Ordering::Relaxed);
    Some(r)
}

/// The stream's clock: embassy-time's monotonic count (OSTM, TICK_HZ), which runs while the core sleeps, as the cycle
/// counter does not. Read inside the mask, the time is the frame's own.
fn clock() -> u64 {
    embassy_time::Instant::now().as_ticks()
}

fn write(ring: &mut Ring, now: impl FnOnce() -> u64, body: &[u8]) {
    let Ring { channel, writer } = ring;
    writer.emit(now, body, &mut |frame| {
        channel
            .as_mut()
            .is_some_and(|c| c.write(frame) == frame.len())
    });
}

/// Takes the ring's channel. Called first thing at boot, MMU off: it only stores the handle. The channel skips a
/// write that does not fit whole, which `write` counts on: a frame is written whole or not at all.
pub fn init(mut channel: rtt_target::UpChannel) {
    channel.set_mode(rtt_target::ChannelMode::NoBlockSkip);
    let _ = with_ring(|ring| ring.channel = Some(channel));
}

/// The MMU is on and embassy-time runs: from now on frames are written. Starts the stream with a heartbeat.
pub fn ready() {
    let _ = with_ring(|ring| ring.writer.set_ready());
    heartbeat();
}

/// Writes one event frame, @p body being `[site LEB128][payload]`. A panic raised while the ring is held loses its
/// frame.
pub fn emit(body: &[u8]) {
    let _ = with_ring(|ring| write(ring, clock, body));
}

/// An RTT channel's descriptor, as SEGGER documents it and rtt-target lays it out; rtt-target keeps an up channel's
/// buffer and offsets private, so the drain reads them here.
#[repr(C)]
struct RttChannel {
    name: *const u8,
    buffer: *mut u8,
    size: usize,
    write: AtomicUsize,
    read: AtomicUsize,
    flags: AtomicUsize,
}

/// The RTT control block's head: up channel 0 follows the two counts.
#[repr(C)]
struct RttHeader {
    id: [u8; 16],
    max_up: usize,
    max_down: usize,
    up0: RttChannel,
}

// SEGGER's layout on a 32-bit target: the 16-byte id and two counts, then the channels at 24 bytes each.
const _: () = assert!(core::mem::offset_of!(RttHeader, up0) == 24);
const _: () = assert!(core::mem::size_of::<RttChannel>() == 24);

unsafe extern "C" {
    #[link_name = "_SEGGER_RTT"]
    static SEGGER_RTT: RttHeader;
}

/// Moves the whole frames in the ring into @p out and frees their room; the bytes moved. 0 when the ring is empty,
/// held (a panic report inside it), or not set up. A probe moves the same read offset, so the two readers must not
/// overlap: either may skip or repeat the other's frames, and a frame boundary is no longer certain.
pub fn drain(out: &mut [u8]) -> usize {
    with_ring(|ring| {
        if ring.channel.is_none() {
            return 0;
        }
        // SAFETY: the ring's channel exists, so rtt_init! has set up the control block, and up 0 is that channel.
        // Interrupts are masked inside `with_ring`, so no frame is half-written while the offsets are read.
        let up0 = unsafe { &(*core::ptr::addr_of!(SEGGER_RTT)).up0 };
        // The buffer and its size are plain fields rtt-target set at init: read them from memory, not as constants.
        // SAFETY: both are aligned fields of the live control block.
        let (buffer, size) = unsafe {
            (
                core::ptr::addr_of!(up0.buffer).read_volatile(),
                core::ptr::addr_of!(up0.size).read_volatile(),
            )
        };
        let (write, read) = (
            up0.write.load(Ordering::Acquire),
            up0.read.load(Ordering::Acquire),
        );
        if buffer.is_null() || write >= size || read >= size {
            // Not this ring's offsets: a probe or a bug moved them.
            return 0;
        }
        // SAFETY: the buffer is up 0's `size` bytes in the RTT region, which nothing frees.
        let bytes = unsafe { core::slice::from_raw_parts(buffer, size) };
        let (n, read) = super::drain::take(bytes, write, read, out);
        up0.read.store(read, Ordering::Release);
        n
    })
    .unwrap_or(0)
}

/// The stream's 64-bit tick count, at embassy-time's TICK_HZ.
pub fn now() -> u64 {
    clock()
}

/// Writes the heartbeat: build id, tick rate, the 64-bit tick count and the drop total. Its reader re-anchors its
/// clock on it and checks it has the right ELF.
pub fn heartbeat() {
    let _ = with_ring(|ring| {
        let ticks = clock();
        let mut body = [0u8; 64];
        let n = heartbeat_body(
            &mut body,
            build_id(),
            embassy_time::TICK_HZ as u32,
            ticks,
            ring.writer.total_drops(),
        );
        write(ring, || ticks, &body[..n]);
    });
}

/// The linker's build id, from the note `linker/build_id.x` places.
fn build_id() -> &'static [u8] {
    unsafe extern "C" {
        static __deluge_build_id_note: [u32; 3];
    }
    // SAFETY: the note is loaded and laid out as an ELF note: name size, id size, type, the name padded to 4, the id.
    unsafe {
        let note = &raw const __deluge_build_id_note;
        let [name_size, id_size, _] = *note;
        let id = note.cast::<u8>().add(12 + ((name_size as usize + 3) & !3));
        core::slice::from_raw_parts(id, (id_size as usize).min(32))
    }
}
