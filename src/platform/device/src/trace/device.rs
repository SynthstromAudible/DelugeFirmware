//! The device's ring: RTT up channel 0 in uncached SRAM, written with IRQ and FIQ masked so a frame is never split by
//! another context's.

use core::cell::UnsafeCell;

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

fn with_ring<R>(f: impl FnOnce(&mut Ring, u32) -> R) -> R {
    let _masked = Masked::new();
    let cycles = crate::services::deluge_cycle_count();
    // SAFETY: interrupts are masked, so nothing else holds the ring.
    f(unsafe { &mut *RING.0.get() }, cycles)
}

fn write(ring: &mut Ring, cycles: u32, body: &[u8]) {
    let Ring { channel, writer } = ring;
    writer.emit(cycles, body, &mut |frame| {
        channel
            .as_mut()
            .is_some_and(|c| c.write(frame) == frame.len())
    });
}

/// Takes the ring's channel. Called first thing at boot, MMU off: it only stores the handle.
pub fn init(channel: rtt_target::UpChannel) {
    with_ring(|ring, _| ring.channel = Some(channel));
}

/// The MMU is on and the cycle counter runs: from now on frames are written. Starts the stream with a heartbeat.
pub fn ready() {
    with_ring(|ring, _| ring.writer.set_ready());
    heartbeat();
}

/// Writes one event frame, @p body being `[site LEB128][payload]`.
pub fn emit(body: &[u8]) {
    with_ring(|ring, cycles| write(ring, cycles, body));
}

/// The stream's 64-bit tick count.
pub fn now() -> u64 {
    with_ring(|ring, cycles| ring.writer.now(cycles))
}

/// Writes the heartbeat: build id, tick rate, the 64-bit tick count and the drop total. Its reader re-anchors its
/// clock on it and checks it has the right ELF.
pub fn heartbeat() {
    with_ring(|ring, cycles| {
        let ticks = ring.writer.now(cycles);
        let mut body = [0u8; 64];
        let n = heartbeat_body(
            &mut body,
            build_id(),
            crate::services::deluge_cycle_hz(),
            ticks,
            ring.writer.total_drops(),
        );
        write(ring, cycles, &body[..n]);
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
