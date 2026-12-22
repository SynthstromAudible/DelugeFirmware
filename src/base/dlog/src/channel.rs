//! A channel: a name and its runtime level. A C++ channel of the same name has the same hash, so one level setting
//! moves both.

use core::sync::atomic::{AtomicBool, AtomicU8, Ordering};

use crate::Level;

/// The FNV-1a hash of a channel's name, as `deluge.base.log`'s.
#[must_use]
pub const fn hash(name: &[u8]) -> u32 {
    let mut hash = 0x811c_9dc5_u32;
    let mut i = 0;
    while i < name.len() {
        hash ^= name[i] as u32;
        hash = hash.wrapping_mul(0x0100_0193);
        i += 1;
    }
    hash
}

/// A channel: its sites admit an event at or above its level.
pub struct Channel {
    name: &'static str,
    hash: u32,
    /// The runtime level, a `Level` as its byte; the channel record points the platform at it.
    pub level: AtomicU8,
    /// A host's: whether the sink has the level.
    registered: AtomicBool,
}

impl Channel {
    /// The channel @p name, at debug.
    #[must_use]
    pub const fn new(name: &'static str) -> Self {
        Self {
            name,
            hash: hash(name.as_bytes()),
            level: AtomicU8::new(Level::Debug as u8),
            registered: AtomicBool::new(false),
        }
    }

    /// Its name.
    #[must_use]
    pub const fn name(&self) -> &'static str {
        self.name
    }

    /// Its name's hash.
    #[must_use]
    pub const fn hash(&self) -> u32 {
        self.hash
    }

    /// Whether an event at @p level passes the channel's runtime level.
    #[inline(always)]
    #[must_use]
    pub fn admits(&'static self, level: Level) -> bool {
        if cfg!(not(target_os = "none")) && !self.registered.load(Ordering::Relaxed) {
            self.register();
        }
        level as u8 >= self.level.load(Ordering::Relaxed)
    }

    /// A host's: hands the level to the sink once one is set, so `DELUGE_LOG` reaches it.
    #[cold]
    fn register(&'static self) {
        if let Some(sink) = crate::sink::sink()
            && !self.registered.swap(true, Ordering::Relaxed)
        {
            (sink.register_channel)(self.name, &self.level);
        }
    }

    /// Sets the runtime level.
    pub fn set_level(&self, level: Level) {
        self.level.store(level as u8, Ordering::Relaxed);
    }
}
