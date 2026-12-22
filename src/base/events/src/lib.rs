//! One event's argument bytes, decoded against its site record and rendered as text, JSON or a single field.
//!
//! The format grammar and the wire encoding are the ones `deluge.base.site` writes (C++): see `format` and `args`.

pub mod args;
pub mod channel;
pub mod device_site;
pub mod format;
pub mod render;
pub mod stream;

#[cfg(feature = "c_abi")]
pub mod abi;

pub use args::{ArgType, Value, decode_args};
pub use format::{FormatError, Hint, Piece, parse};
pub use render::{event_name, field, json_string, render_json, render_text};

/// A log line's site kind (`DELUGE_EVENTS_KIND_LOG`).
pub const KIND_LOG: u8 = 1;
/// A contract check's site kind (`DELUGE_EVENTS_KIND_CONTRACT`): its frame is a violation, after which the device
/// halts.
pub const KIND_CONTRACT: u8 = 2;
/// A synchronous span's site kind (`DELUGE_EVENTS_KIND_SPAN`): its begin frame holds its arguments then the context
/// id; its end frame only the context id, its top bit set.
pub const KIND_SPAN: u8 = 3;
/// A counter's site kind (`DELUGE_EVENTS_KIND_COUNTER`): each frame is one sample, its single value.
pub const KIND_COUNTER: u8 = 4;
/// A stat's site kind (`DELUGE_EVENTS_KIND_STAT`): each frame reports count, min, max (u32) and sum (u64).
pub const KIND_STAT: u8 = 5;

/// A call site's record: what its frames' argument bytes mean.
#[derive(Clone, Copy, Debug)]
pub struct Site<'a> {
    /// The event kind: one of the KIND_* values.
    pub kind: u8,
    /// The level, 0 (trace) to 4 (error).
    pub level: u8,
    /// The channel's name.
    pub channel: &'a str,
    /// The format text.
    pub format: &'a str,
    /// One type code per argument, in order.
    pub arg_types: &'a [u8],
}

/// The level names, by level.
pub const LEVEL_NAMES: [&str; 6] = ["trace", "debug", "info", "warn", "error", "off"];
