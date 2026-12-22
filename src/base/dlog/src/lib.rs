//! Typed call-site events for Rust, in the event stream C++'s `deluge.base.log` and `deluge.base.profile` write: each
//! site's frame is its record's id and its arguments' bytes; the record (kind, level, channel, format, argument types,
//! file and line) is written once, at build time on the device and on first use on a host.
#![no_std]

mod arg;
mod body;
mod channel;
mod sink;

pub use arg::Arg;
pub use body::Body;
pub use channel::{Channel, hash};
pub use sink::{Sink, emit, emit_span, set_sink};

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

macro_rules! floors {
    ($($feature:literal => $level:ident),* $(,)?) => {
        $(
            #[cfg(feature = $feature)]
            const FEATURE_FLOOR: Option<Level> = Some(Level::$level);
        )*
        #[cfg(not(any($(feature = $feature),*)))]
        const FEATURE_FLOOR: Option<Level> = None;
    };
}

floors!(
    "floor-trace" => Trace,
    "floor-debug" => Debug,
    "floor-info" => Info,
    "floor-warn" => Warn,
    "floor-error" => Error,
    "floor-off" => Off,
);

/// The compile-time floor: a site below it is compiled out, record and all. Its `floor-*` feature, or debug on the
/// device and trace on a host.
pub const FLOOR: Level = match FEATURE_FLOOR {
    Some(level) => level,
    None if cfg!(target_os = "none") => Level::Debug,
    None => Level::Trace,
};
