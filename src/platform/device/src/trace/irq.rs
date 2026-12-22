//! Interrupt contexts: each GIC interrupt a handler is registered for gets a context slot (16 upward, in registration
//! order), so a span inside its handler lands on its own track instead of the tier it interrupted. Spans exist only at
//! the trace floor, and so do the slots: there the HAL's `trace` feature calls the hooks here on registration and
//! around each handler, and below it no interrupt pays for them. The stream names each slot's interrupt in an
//! `IRQ_SLOT` frame with each heartbeat, so a reader that attaches late learns them too, and on each registration once
//! the stream is up.

#[cfg(feature = "floor-trace")]
use core::sync::atomic::AtomicBool;
use core::sync::atomic::{AtomicU8, AtomicU16, AtomicUsize, Ordering};

/// `IRQ_SLOT`, the reserved site that names a slot's interrupt.
#[cfg(feature = "floor-trace")]
const IRQ_SLOT: u8 = 7;

/// The image's slots.
#[cfg(feature = "floor-trace")]
static TABLE: Table = Table::new();
/// The stream is up: a registration writes its slot's frame.
#[cfg(feature = "floor-trace")]
static ANNOUNCING: AtomicBool = AtomicBool::new(false);

/// The slot of the interrupt whose handler is running, if any: the context id a span there carries.
#[cfg(feature = "floor-trace")]
pub fn current() -> Option<u8> {
    TABLE.current()
}

/// Below the trace floor no interrupt has a slot.
#[cfg(not(feature = "floor-trace"))]
pub fn current() -> Option<u8> {
    None
}

/// Writes every slot's `IRQ_SLOT` frame, and from now on each new one's as it is registered. At each heartbeat.
#[cfg(feature = "floor-trace")]
pub fn announce() {
    ANNOUNCING.store(true, Ordering::Relaxed);
    TABLE.for_each_slot(emit_slot);
}

/// Below the trace floor there are no slots to name.
#[cfg(not(feature = "floor-trace"))]
pub fn announce() {}

#[cfg(feature = "floor-trace")]
fn emit_slot(slot: u8, irq: u16) {
    let [lo, hi] = irq.to_le_bytes();
    crate::trace::emit(&[IRQ_SLOT, slot, lo, hi]);
}

/// rza1-hal's hook: a handler was registered for GIC interrupt @p id. `[task]`
#[cfg(feature = "floor-trace")]
#[unsafe(no_mangle)]
pub fn _rza1_trace_irq_registered(id: u16) {
    // Masked: a registration from another context must not take the same slot.
    match critical_section::with(|_| TABLE.registered(id)) {
        Some(slot) if ANNOUNCING.load(Ordering::Relaxed) => emit_slot(slot, id),
        Some(_) => {}
        None if TIER_SGIS.contains(&id) => {}
        None => {
            static WARNED: AtomicBool = AtomicBool::new(false);
            if !WARNED.swap(true, Ordering::Relaxed) {
                dlog::warn!(
                    "platform",
                    "irq {id} has no context slot: its spans stay on the tier it interrupts",
                    id
                );
            }
        }
    }
}

/// rza1-hal's hook: interrupt @p id's handler is about to run; returns what [`_rza1_trace_irq_exit`] restores.
/// `[isr]`
#[cfg(feature = "floor-trace")]
#[unsafe(no_mangle)]
pub fn _rza1_trace_irq_enter(id: u16) -> u8 {
    TABLE.enter(id)
}

/// rza1-hal's hook: the handler entered with @p saved has returned. `[isr]`
#[cfg(feature = "floor-trace")]
#[unsafe(no_mangle)]
pub fn _rza1_trace_irq_exit(saved: u8) {
    TABLE.exit(saved);
}

/// The first interrupt context id; the tiers are below it.
pub const FIRST_SLOT: u8 = 16;
/// The most interrupts with a slot: context ids are 7 bits, the top bit marking a span's end.
pub const SLOTS: usize = 112;
/// The software interrupts that run the audio and storage tiers' executors (`runtime::device`): their handlers are
/// those tiers, which mark themselves, so they get no slot and a span inside one is on its tier's track.
pub const TIER_SGIS: [u16; 2] = [8, 9];

/// The slots: their interrupts in registration order, and the one running now.
pub struct Table {
    irqs: [AtomicU16; SLOTS],
    count: AtomicUsize,
    current: AtomicU8,
}

impl Table {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            irqs: [const { AtomicU16::new(0) }; SLOTS],
            count: AtomicUsize::new(0),
            current: AtomicU8::new(0),
        }
    }

    /// A handler was registered for interrupt @p irq: its slot, the next free one, unless it has one already or none
    /// is left.
    pub fn registered(&self, irq: u16) -> Option<u8> {
        if TIER_SGIS.contains(&irq) {
            return None;
        }
        if let Some(slot) = self.slot_of(irq) {
            return Some(slot);
        }
        // The caller masks interrupts around a registration, so two never take one slot.
        let n = self.count.load(Ordering::Relaxed);
        if n == SLOTS {
            return None;
        }
        self.irqs[n].store(irq, Ordering::Relaxed);
        self.count.store(n + 1, Ordering::Release);
        Some(FIRST_SLOT + n as u8)
    }

    /// Interrupt @p irq's slot, if it has one. A walk of the registered ones: a few dozen at most.
    pub fn slot_of(&self, irq: u16) -> Option<u8> {
        let n = self.count.load(Ordering::Acquire);
        (0..n)
            .find(|&i| self.irqs[i].load(Ordering::Relaxed) == irq)
            .map(|i| FIRST_SLOT + i as u8)
    }

    /// Interrupt @p irq's handler is about to run: its slot is current (none without one); returns the context to
    /// restore.
    pub fn enter(&self, irq: u16) -> u8 {
        self.current
            .swap(self.slot_of(irq).unwrap_or(0), Ordering::Relaxed)
    }

    /// The handler entered with @p saved has returned.
    pub fn exit(&self, saved: u8) {
        self.current.store(saved, Ordering::Relaxed);
    }

    /// The slot of the interrupt whose handler is running, if any.
    pub fn current(&self) -> Option<u8> {
        match self.current.load(Ordering::Relaxed) {
            0 => None,
            slot => Some(slot),
        }
    }

    /// Calls @p f with each slot and its interrupt.
    pub fn for_each_slot(&self, mut f: impl FnMut(u8, u16)) {
        let n = self.count.load(Ordering::Acquire);
        for (i, irq) in self.irqs[..n].iter().enumerate() {
            f(FIRST_SLOT + i as u8, irq.load(Ordering::Relaxed));
        }
    }
}

impl Default for Table {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn slots_follow_registration_and_nest() {
        let t = Table::new();
        assert_eq!(t.registered(73), Some(16));
        assert_eq!(t.registered(41), Some(17));
        assert_eq!(
            t.registered(73),
            Some(16),
            "a second registration keeps its slot"
        );
        assert_eq!(t.slot_of(73), Some(16));
        assert_eq!(t.slot_of(41), Some(17));
        assert_eq!(t.current(), None);
        let outer = t.enter(73);
        let inner = t.enter(41);
        assert_eq!(t.current(), Some(17));
        t.exit(inner);
        assert_eq!(t.current(), Some(16));
        t.exit(outer);
        assert_eq!(t.current(), None);
    }

    #[test]
    fn the_113th_registration_gets_no_slot_and_runs_as_the_tier() {
        let t = Table::new();
        for id in 100..212u16 {
            assert!(t.registered(id).is_some());
        }
        assert_eq!(t.registered(212), None);
        assert_eq!(t.slot_of(212), None);
        let saved = t.enter(212);
        assert_eq!(t.current(), None);
        t.exit(saved);
    }

    #[test]
    fn a_tier_executors_interrupt_runs_as_its_tier_and_one_inside_it_has_its_slot() {
        let t = Table::new();
        assert_eq!(t.registered(TIER_SGIS[0]), None);
        assert_eq!(t.registered(73), Some(16));
        let audio = t.enter(TIER_SGIS[0]);
        assert_eq!(t.current(), None);
        let dma = t.enter(73);
        assert_eq!(t.current(), Some(16));
        t.exit(dma);
        assert_eq!(t.current(), None);
        t.exit(audio);
    }

    #[test]
    fn each_slot_is_listed_with_its_interrupt() {
        let t = Table::new();
        t.registered(73);
        t.registered(266);
        let mut seen = Vec::new();
        t.for_each_slot(|slot, irq| seen.push((slot, irq)));
        assert_eq!(seen, [(16, 73), (17, 266)]);
    }
}
