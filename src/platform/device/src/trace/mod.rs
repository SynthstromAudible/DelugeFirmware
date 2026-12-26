//! The event stream's firmware side; deluge-sdk's `deluge-events-emit` writes it. Here: the tiers as a span's context
//! (the interrupts that run their executors are those tiers), the DSP bench's measure of the platform's sites, and the
//! host app's sink.

#[cfg(all(target_os = "none", feature = "floor-trace"))]
mod bench;
pub mod host_sink;

/// The software interrupts that run the audio and storage tiers' executors (`runtime::device`).
pub const TIER_SGIS: [u16; 2] = [8, 9];

/// The firmware's execution contexts: its tiers. The tiers' own interrupts are not contexts of their own.
struct Tiers;

impl deluge_events_emit::Contexts for Tiers {
    fn current() -> u8 {
        crate::tier::current() as u8
    }

    const OWN_IRQS: &'static [u16] = &TIER_SGIS;
}

deluge_events_emit::set_contexts!(Tiers);

#[cfg(test)]
mod tests {
    use crate::tier::{Tier, enter};

    #[test]
    fn a_span_records_the_tier_it_runs_on() {
        let audio = enter(Tier::Audio);
        let (body, n) = deluge_events_emit::span_body(&[0x40], false).unwrap();
        assert_eq!(&body[..n], &[0x40, Tier::Audio as u8]);
        let (body, n) = deluge_events_emit::span_body(&[0x40], true).unwrap();
        assert_eq!(&body[..n], &[0x40, Tier::Audio as u8 | 0x80]);
        drop(audio);
        let (body, n) = deluge_events_emit::span_body(&[0x40], false).unwrap();
        assert_eq!(&body[..n], &[0x40, crate::tier::current() as u8]);
    }
}
