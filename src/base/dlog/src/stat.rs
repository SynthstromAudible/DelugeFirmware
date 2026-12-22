//! A stat: count, min, max and sum of u32 samples, added in place by one context and reported by the platform (at
//! each heartbeat on the device, which walks `.deluge.stats`; when asked on a host). Its channel gates the report, at
//! trace, not the add. One `stat!` site is one stat.

use core::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, AtomicU64, AtomicUsize, Ordering};

use crate::{Channel, Level};

/// A stat's accumulator, field for field `DelugeStat` (`deluge_base_events.h`).
#[repr(C)]
pub struct StatRecord {
    site: AtomicUsize,
    level: *const AtomicU8,
    count: AtomicU32,
    min: AtomicU32,
    max: AtomicU32,
    reserved: u32,
    sum: AtomicU64,
}

// SAFETY: every field the record changes is an atomic; `level` points at its channel's atomic level.
unsafe impl Sync for StatRecord {}

/// What a stat holds since its last report.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct StatValues {
    pub site: usize,
    pub count: u32,
    pub min: u32,
    pub max: u32,
    pub sum: u64,
}

impl StatRecord {
    /// An empty stat on the channel whose level is @p level.
    #[must_use]
    pub const fn new(level: &'static AtomicU8) -> Self {
        Self {
            site: AtomicUsize::new(0),
            level: core::ptr::from_ref(level),
            count: AtomicU32::new(0),
            min: AtomicU32::new(u32::MAX),
            max: AtomicU32::new(0),
            reserved: 0,
            sum: AtomicU64::new(0),
        }
    }

    /// Adds @p sample, the stat's frames naming site @p id. On the device one context adds and the platform takes
    /// the record with interrupts masked, so plain loads and stores do; a host takes it from another thread.
    #[inline(always)]
    pub fn add(&self, id: usize, sample: u32) {
        const R: Ordering = Ordering::Relaxed;
        self.site.store(id, R);
        if cfg!(target_os = "none") {
            self.count.store(self.count.load(R).wrapping_add(1), R);
            self.min.store(self.min.load(R).min(sample), R);
            self.max.store(self.max.load(R).max(sample), R);
            self.sum
                .store(self.sum.load(R).wrapping_add(u64::from(sample)), R);
        } else {
            self.count.fetch_add(1, R);
            self.min.fetch_min(sample, R);
            self.max.fetch_max(sample, R);
            self.sum.fetch_add(u64::from(sample), R);
        }
    }

    /// What it holds now.
    #[must_use]
    pub fn values(&self) -> StatValues {
        const R: Ordering = Ordering::Relaxed;
        StatValues {
            site: self.site.load(R),
            count: self.count.load(R),
            min: self.min.load(R),
            max: self.max.load(R),
            sum: self.sum.load(R),
        }
    }
}

/// A host's stat: its record, its channel, and whether the sink has the record.
pub struct HostStat {
    record: StatRecord,
    channel: &'static Channel,
    registered: AtomicBool,
}

impl HostStat {
    #[must_use]
    pub const fn new(channel: &'static Channel) -> Self {
        Self {
            record: StatRecord::new(&channel.level),
            channel,
            registered: AtomicBool::new(false),
        }
    }

    /// Adds @p sample, handing the record (and the channel's level) to the sink first if it has not yet.
    pub fn add(&'static self, id: usize, sample: u32) {
        if !self.registered.load(Ordering::Relaxed)
            && let Some(sink) = crate::sink::sink()
            && !self.registered.swap(true, Ordering::Relaxed)
        {
            let _ = self.channel.admits(Level::Trace);
            (sink.register_stat)(&self.record);
        }
        self.record.add(id, sample);
    }
}
