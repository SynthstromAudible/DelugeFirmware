//! The Deluge file upgrader: reads a song or preset as the firmware reads it, converts every form the latest
//! releases no longer write and every form this firmware reads only as its own (a DX7 on an oscillator becomes the
//! sound's DX7 engine), and writes the firmware's JSON.
#![forbid(unsafe_code)]

pub mod passes;
pub mod report;
pub mod tree;
pub mod upgrade;
pub mod version;

/// Why a file could not be upgraded.
#[derive(Debug, thiserror::Error)]
pub enum UpgradeError {
    /// The file is not a document the firmware would read.
    #[error("not a Deluge document: {0}")]
    Malformed(&'static str),
    /// The file's tags do not nest: an end tag closes another element than the one open, or an element is never
    /// closed. The firmware's parser refuses such a file; the message names the tags and lines so it can be fixed.
    #[error("bad tags: {0}")]
    BadTags(String),
    /// The file could not be read or written.
    #[error(transparent)]
    Io(#[from] std::io::Error),
}
