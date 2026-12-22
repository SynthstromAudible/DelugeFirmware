//! What the site macros expand to. Not an API: its shape follows the macros.

pub use crate::span::end as span_end;
pub use crate::stat::HostStat;

use core::cell::UnsafeCell;
use core::hint::spin_loop;
use core::sync::atomic::{AtomicU8, Ordering};

/// The most arguments one site takes (the site macros refuse more).
pub const MAX_ARGS: usize = 16;

/// A host-form call-site record, field for field `DelugeEventsSite` (`deluge_base_events.h`).
#[repr(C)]
pub struct HostSite {
    pub kind: u8,
    pub level: u8,
    pub arg_count: u8,
    pub reserved: u8,
    pub arg_types: *const u8,
    pub channel: *const u8,
    pub channel_len: usize,
    pub format: *const u8,
    pub format_len: usize,
    pub file: *const u8,
    pub file_len: usize,
    pub line: u32,
}

/// A site's text fields, as its macro knows them.
pub struct SiteText {
    pub kind: u8,
    pub level: u8,
    pub channel: &'static str,
    pub format: &'static str,
    pub file: &'static str,
    pub line: u32,
}

const EMPTY: u8 = 0;
const BUSY: u8 = 1;
const READY: u8 = 2;

/// A host site's record, filled on its first use: its arguments' type codes are known only where the site's generic
/// helper is instantiated. Its address is the site's id.
pub struct OnceSite {
    state: AtomicU8,
    site: UnsafeCell<HostSite>,
    codes: UnsafeCell<[u8; MAX_ARGS]>,
}

// SAFETY: `site` and `codes` are written once, by the caller that wins `state`'s EMPTY → BUSY, and read only after
// `state` is READY.
unsafe impl Sync for OnceSite {}

impl OnceSite {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            state: AtomicU8::new(EMPTY),
            site: UnsafeCell::new(HostSite {
                kind: 0,
                level: 0,
                arg_count: 0,
                reserved: 0,
                arg_types: core::ptr::null(),
                channel: core::ptr::null(),
                channel_len: 0,
                format: core::ptr::null(),
                format_len: 0,
                file: core::ptr::null(),
                file_len: 0,
                line: 0,
            }),
            codes: UnsafeCell::new([0; MAX_ARGS]),
        }
    }

    /// The site's id, its record filled from @p text and @p codes on first use.
    pub fn id(&'static self, text: SiteText, codes: &[u8]) -> u64 {
        if self.state.load(Ordering::Acquire) != READY {
            if self
                .state
                .compare_exchange(EMPTY, BUSY, Ordering::Acquire, Ordering::Acquire)
                .is_ok()
            {
                let n = codes.len().min(MAX_ARGS);
                // SAFETY: this caller won EMPTY → BUSY, so it alone writes, and no one reads before READY.
                unsafe {
                    let stored = &mut *self.codes.get();
                    stored[..n].copy_from_slice(&codes[..n]);
                    *self.site.get() = HostSite {
                        kind: text.kind,
                        level: text.level,
                        arg_count: n as u8,
                        reserved: 0,
                        arg_types: stored.as_ptr(),
                        channel: text.channel.as_ptr(),
                        channel_len: text.channel.len(),
                        format: text.format.as_ptr(),
                        format_len: text.format.len(),
                        file: text.file.as_ptr(),
                        file_len: text.file.len(),
                        line: text.line,
                    };
                }
                self.state.store(READY, Ordering::Release);
            } else {
                while self.state.load(Ordering::Acquire) != READY {
                    spin_loop();
                }
            }
        }
        self.site.get() as usize as u64
    }
}

impl Default for OnceSite {
    fn default() -> Self {
        Self::new()
    }
}

/// A channel's record (`DelugeEventsChannel`) in `.deluge.channels`: its name's hash and its level, which the
/// platform sets from the host's level requests.
#[repr(C)]
pub struct ChannelRecord {
    pub hash: u32,
    pub level: *const AtomicU8,
}

// SAFETY: the record is read-only; its level is an atomic.
unsafe impl Sync for ChannelRecord {}
