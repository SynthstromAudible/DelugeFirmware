//! Stats: count, min, max and sum accumulators the C++ code adds samples to in place (`deluge.base.profile`), each a
//! `DelugeStat` record in `.deluge.stats`. The heartbeat task reports each one whose channel is at trace as a stat
//! frame and resets it; a tool that reads them per phase turns that off and takes them itself.

use core::sync::atomic::{AtomicBool, AtomicU8, Ordering};

/// A stat's record (`DelugeStat`).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct DelugeStat {
    /// Its site id, set by its first add; 0 until then.
    pub site: usize,
    /// Its channel's runtime level, an atomic byte.
    pub level: *mut core::ffi::c_void,
    pub count: u32,
    pub min: u32,
    pub max: u32,
    pub reserved: u32,
    pub sum: u64,
}

/// The trace level: a stat is reported only when its channel is at it.
const TRACE: u8 = 0;
/// A stat frame's body: the site id (LEB128, at most 10 bytes), then count, min, max and sum.
pub const BODY_MAX: usize = 10 + 4 * 3 + 8;

/// Whether the heartbeat reports the stats.
static REPORTING: AtomicBool = AtomicBool::new(true);

impl DelugeStat {
    /// Copies the stat and resets it; None, unchanged, when it has never been added to.
    pub fn take(&mut self) -> Option<DelugeStat> {
        if self.site == 0 {
            return None;
        }
        let taken = *self;
        self.count = 0;
        self.min = u32::MAX;
        self.max = 0;
        self.sum = 0;
        Some(taken)
    }

    /// Copies the stat and resets it when it has samples since its last report and its channel is at trace.
    pub fn take_due(&mut self) -> Option<DelugeStat> {
        if self.site == 0 || self.count == 0 || !self.traced() {
            return None;
        }
        self.take()
    }

    /// Whether its channel is at trace.
    fn traced(&self) -> bool {
        // SAFETY: a stat's level points at its channel's atomic byte, which outlives it.
        !self.level.is_null()
            && unsafe { (*self.level.cast::<AtomicU8>()).load(Ordering::Relaxed) } == TRACE
    }
}

/// The body of @p stat's stat frame. Its length.
pub fn stat_body(out: &mut [u8; BODY_MAX], stat: &DelugeStat) -> usize {
    let mut n = 0;
    let mut v = stat.site as u64;
    loop {
        let b = (v & 0x7f) as u8;
        v >>= 7;
        if v == 0 {
            out[n] = b;
            n += 1;
            break;
        }
        out[n] = b | 0x80;
        n += 1;
    }
    for word in [stat.count, stat.min, stat.max] {
        out[n..n + 4].copy_from_slice(&word.to_le_bytes());
        n += 4;
    }
    out[n..n + 8].copy_from_slice(&stat.sum.to_le_bytes());
    n + 8
}

/// Reports through @p emit each stat in @p stats that @p take_due takes: one with samples since its last report whose
/// channel is at trace, copied and reset (with interrupts masked, on the device: the stats are raw pointers, as the
/// audio tier adds to them while this runs).
pub fn report(
    stats: *mut [DelugeStat],
    take_due: &mut dyn FnMut(*mut DelugeStat) -> Option<DelugeStat>,
    emit: &mut dyn FnMut(&[u8]),
) {
    for i in 0..stats.len() {
        if let Some(taken) = take_due(stats.cast::<DelugeStat>().wrapping_add(i)) {
            let mut body = [0u8; BODY_MAX];
            let n = stat_body(&mut body, &taken);
            emit(&body[..n]);
        }
    }
}

/// Every stat record in the image; none in a host build (the host sink keeps its own). Raw: the audio tier writes
/// them, so a reference may only be made with interrupts masked.
pub fn records() -> *mut [DelugeStat] {
    #[cfg(target_os = "none")]
    {
        unsafe extern "C" {
            static mut __deluge_stats_start: DelugeStat;
            static mut __deluge_stats_end: DelugeStat;
        }
        let start = &raw mut __deluge_stats_start;
        let end = &raw mut __deluge_stats_end;
        // SAFETY: the linker script places only stat records between the two symbols.
        let len = unsafe { end.offset_from(start) } as usize;
        core::ptr::slice_from_raw_parts_mut(start, len)
    }
    #[cfg(not(target_os = "none"))]
    {
        core::ptr::slice_from_raw_parts_mut(
            core::ptr::NonNull::<DelugeStat>::dangling().as_ptr(),
            0,
        )
    }
}

/// Copies the stat at @p stat and resets it, interrupts masked on the device so an audio-tier add is never torn.
///
/// # Safety
/// @p stat points at a live stat that only the audio tier and this function write.
pub unsafe fn take(stat: *mut DelugeStat) -> Option<DelugeStat> {
    #[cfg(target_os = "none")]
    let _masked = crate::trace::Masked::new();
    // SAFETY: the caller's; with interrupts masked, nothing else writes it while the reference lives.
    unsafe { (*stat).take() }
}

/// As `take`, only for a stat due a report.
fn take_due(stat: *mut DelugeStat) -> Option<DelugeStat> {
    #[cfg(target_os = "none")]
    let _masked = crate::trace::Masked::new();
    // SAFETY: `report` passes only `records()`' stats; with interrupts masked, nothing else writes one meanwhile.
    unsafe { (*stat).take_due() }
}

/// Reports and resets every traced stat now.
pub fn report_now() {
    report(records(), &mut take_due, &mut |body| {
        crate::trace::emit(body)
    });
}

/// Whether the heartbeat reports the stats.
pub fn set_reporting(on: bool) {
    REPORTING.store(on, Ordering::Relaxed);
}

/// The heartbeat's report, unless a tool has turned it off.
pub fn heartbeat() {
    if REPORTING.load(Ordering::Relaxed) {
        report_now();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use deluge_events_decode::stream::{Decoder, Event};

    fn stat(site: usize, level: &AtomicU8, values: &[u32]) -> DelugeStat {
        let mut s = DelugeStat {
            site,
            level: (level as *const AtomicU8).cast_mut().cast(),
            count: 0,
            min: u32::MAX,
            max: 0,
            reserved: 0,
            sum: 0,
        };
        for &v in values {
            s.count += 1;
            s.min = s.min.min(v);
            s.max = s.max.max(v);
            s.sum += u64::from(v);
        }
        s
    }

    #[test]
    fn a_report_emits_each_traced_stat_and_resets_it() {
        let trace = AtomicU8::new(0);
        let mut stats = [stat(0x40, &trace, &[10, 30])];
        let mut frames = Vec::new();
        report(
            &raw mut stats,
            &mut |s| unsafe { (*s).take_due() },
            &mut |b| frames.push(b.to_vec()),
        );
        let mut want = vec![0x40];
        for v in [2u32, 10, 30] {
            want.extend_from_slice(&v.to_le_bytes());
        }
        want.extend_from_slice(&40u64.to_le_bytes());
        assert_eq!(frames, vec![want]);
        assert_eq!(
            (stats[0].count, stats[0].min, stats[0].max, stats[0].sum),
            (0, u32::MAX, 0, 0)
        );
    }

    #[test]
    fn a_stat_above_trace_never_added_to_or_with_no_new_samples_is_not_reported() {
        let debug = AtomicU8::new(1);
        let trace = AtomicU8::new(0);
        let mut stats = [
            stat(0x40, &debug, &[5]),
            stat(0, &trace, &[]),
            stat(0x44, &trace, &[]),
        ];
        let mut frames = 0;
        report(
            &raw mut stats,
            &mut |s| unsafe { (*s).take_due() },
            &mut |_| frames += 1,
        );
        assert_eq!(frames, 0);
        assert_eq!(stats[0].count, 1);
    }

    #[test]
    fn the_decoder_reads_a_stat_frame() {
        let trace = AtomicU8::new(0);
        let mut body = [0u8; BODY_MAX];
        // A site id of two LEB128 bytes.
        let n = stat_body(&mut body, &stat(0x4040, &trace, &[7]));
        let mut w = super::super::writer::Writer::new();
        w.set_ready();
        let mut bytes = Vec::new();
        w.emit(|| 5, &body[..n], &mut |f: &[u8]| {
            bytes.extend_from_slice(f);
            true
        });
        let mut d = Decoder::new();
        let events = d.feed(&bytes);
        let Event::Log { id, args, .. } = &events[0] else {
            panic!("{events:?}");
        };
        assert_eq!(*id, 0x4040);
        assert_eq!(
            deluge_events_decode::render::stat_parts(args),
            Some((1, 7, 7, 7))
        );
    }

    #[test]
    fn the_record_has_the_c_layout() {
        let ptr = core::mem::size_of::<usize>();
        assert_eq!(core::mem::offset_of!(DelugeStat, count), 2 * ptr);
        assert_eq!(core::mem::offset_of!(DelugeStat, sum), 2 * ptr + 16);
        assert_eq!(core::mem::size_of::<DelugeStat>(), 2 * ptr + 24);
    }
}
