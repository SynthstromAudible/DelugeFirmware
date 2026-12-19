//! The event stream: the frames the device writes into RTT up channel 0 for `deluge-events` to decode. C++ call sites
//! reach it through `deluge_trace_emit`; text, Rust `log` calls and panics through the reserved sites here.

pub mod log_backend;
pub mod truncate;
pub mod writer;

#[cfg(all(target_os = "none", feature = "rtt"))]
mod device;
#[cfg(all(target_os = "none", feature = "rtt"))]
pub use device::{emit, heartbeat, init, now, ready};

/// Without a ring (host builds, or a device build without `rtt`), frames go nowhere.
#[cfg(not(all(target_os = "none", feature = "rtt")))]
pub fn emit(_body: &[u8]) {}

/// The stream's clock; 0 without a ring.
#[cfg(not(all(target_os = "none", feature = "rtt")))]
pub fn now() -> u64 {
    0
}

/// Writes @p bytes as text frames: lines the decoder rebuilds and prints as they are. Text written here and by
/// other contexts at once may interleave, as on any shared console.
pub fn text(bytes: &[u8]) {
    for chunk in bytes.chunks(writer::TEXT_CHUNK) {
        let mut body = [0u8; 2 + writer::TEXT_CHUNK];
        let n = writer::text_body(&mut body, chunk);
        emit(&body[..n]);
    }
}

/// Writes a panic's message (at most MESSAGE_MAX bytes) as a panic frame.
pub fn panic(info: &core::panic::PanicInfo) {
    use core::fmt::Write;
    let mut body = [0u8; 2 + writer::MESSAGE_MAX];
    body[0] = writer::site::PANIC;
    let mut t = truncate::Truncating::new(&mut body[2..]);
    let _ = write!(t, "{info}");
    let n = t.finish();
    body[1] = n as u8;
    emit(&body[..2 + n]);
}
