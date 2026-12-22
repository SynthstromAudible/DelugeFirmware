//! Typed call-site events for Rust, in the event stream C++'s `deluge.base.log` and `deluge.base.profile` write: each
//! site's frame is its record's id and its arguments' bytes; the record (kind, level, channel, format, argument types,
//! file and line) is written once, at build time on the device and on first use on a host.
//!
//! ```
//! mod dlog_channels {
//!     dlog::channel!(storage);
//! }
//! fn main() {
//!     let (n, us) = (5u32, 12u64);
//!     dlog::info!("storage", "loaded {count} samples in {:us}", n, us);
//! }
//! ```
//!
//! A site's arguments match its format's placeholders:
//!
//! ```compile_fail
//! mod dlog_channels {
//!     dlog::channel!(storage);
//! }
//! fn main() {
//!     dlog::info!("storage", "loaded {} in {}", 5u32);
//! }
//! ```
//!
//! A span brackets a closure, never an await; a future is instrumented instead:
//!
//! ```compile_fail
//! mod dlog_channels {
//!     dlog::channel!(storage);
//! }
//! fn main() {
//!     let _ = dlog::span!("storage", "read", async {});
//! }
//! ```
//!
//! and a site's channel is declared in the crate's `dlog_channels`:
//!
//! ```compile_fail
//! mod dlog_channels {
//!     dlog::channel!(storage);
//! }
//! fn main() {
//!     dlog::info!("audio", "no such channel");
//! }
//! ```
#![no_std]

mod arg;
mod body;
mod channel;
mod sink;
mod span;
mod stat;

#[doc(hidden)]
pub mod __private {
    pub use crate::private::*;
}
mod private;

pub use arg::Arg;
pub use body::Body;
pub use channel::{Channel, hash};
pub use sink::{Sink, emit, emit_span, set_sink};
pub use span::{Instrument, Instrumented, SpanSite};
pub use stat::{StatRecord, StatValues};

pub use dlog_macros::{count, debug, error, info, span, span_site, stat, trace, warn};

/// Declares channel @p name: `pub static <name>: dlog::Channel`, at debug, and on the device its record in
/// `.deluge.channels`, so the host's level requests reach it. A crate's sites find their channels in its
/// `dlog_channels` module, so declare them there: `mod dlog_channels { dlog::channel!(storage); }`.
#[macro_export]
macro_rules! channel {
    ($name:ident) => {
        #[allow(non_upper_case_globals)]
        pub static $name: $crate::Channel = $crate::Channel::new(stringify!($name));
        #[cfg(target_os = "none")]
        const _: () = {
            #[used]
            #[unsafe(link_section = ".deluge.channels")]
            static RECORD: $crate::__private::ChannelRecord = $crate::__private::ChannelRecord {
                hash: $crate::hash(stringify!($name).as_bytes()),
                level: &$name.level,
            };
        };
    };
}

/// A site's level: DELUGE_EVENTS_TRACE … DELUGE_EVENTS_ERROR, and OFF, which admits nothing.
#[repr(u8)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Off = 5,
}

impl Level {
    /// The level a stored byte names; above `Off` reads as `Off`.
    #[must_use]
    pub const fn from_u8(v: u8) -> Self {
        match v {
            0 => Self::Trace,
            1 => Self::Debug,
            2 => Self::Info,
            3 => Self::Warn,
            4 => Self::Error,
            _ => Self::Off,
        }
    }
}

/// The lowest floor any `floor-*` feature asks for: features unify across a build, and each one asks that its level
/// be compiled in.
const FEATURE_FLOOR: Option<Level> = if cfg!(feature = "floor-trace") {
    Some(Level::Trace)
} else if cfg!(feature = "floor-debug") {
    Some(Level::Debug)
} else if cfg!(feature = "floor-info") {
    Some(Level::Info)
} else if cfg!(feature = "floor-warn") {
    Some(Level::Warn)
} else if cfg!(feature = "floor-error") {
    Some(Level::Error)
} else if cfg!(feature = "floor-off") {
    Some(Level::Off)
} else {
    None
};

/// The compile-time floor: a site below it is compiled out, record and all. Its `floor-*` feature, or debug on the
/// device and trace on a host.
pub const FLOOR: Level = match FEATURE_FLOOR {
    Some(level) => level,
    None if cfg!(target_os = "none") => Level::Debug,
    None => Level::Trace,
};

/// A trace-level site's items, kept only when trace is compiled in: an item nested in a branch `FLOOR` makes dead is
/// not removed with it, and a `#[used]` record (a stat's) would stay in the image.
#[doc(hidden)]
#[cfg(any(
    feature = "floor-trace",
    all(
        not(any(
            feature = "floor-debug",
            feature = "floor-info",
            feature = "floor-warn",
            feature = "floor-error",
            feature = "floor-off"
        )),
        not(target_os = "none")
    )
))]
#[macro_export]
macro_rules! __if_trace {
    ($($t:tt)*) => { $($t)* };
}

/// Below the trace floor a trace-level site is nothing.
#[doc(hidden)]
#[cfg(not(any(
    feature = "floor-trace",
    all(
        not(any(
            feature = "floor-debug",
            feature = "floor-info",
            feature = "floor-warn",
            feature = "floor-error",
            feature = "floor-off"
        )),
        not(target_os = "none")
    )
)))]
#[macro_export]
macro_rules! __if_trace {
    ($($t:tt)*) => {};
}

// `__if_trace!`'s condition is FLOOR's at trace.
const _: () = assert!(
    cfg!(any(
        feature = "floor-trace",
        all(
            not(any(
                feature = "floor-debug",
                feature = "floor-info",
                feature = "floor-warn",
                feature = "floor-error",
                feature = "floor-off"
            )),
            not(target_os = "none")
        )
    )) == matches!(FLOOR, Level::Trace)
);
