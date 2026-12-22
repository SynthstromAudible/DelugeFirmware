//! The `log::Log` backend: Rust `log` calls as rust-log frames, formatted on the device. Native Rust sites replace
//! the platform's own calls later; this stays for dependencies.

use core::fmt::{self, Write};

use super::truncate::Truncating;
use super::writer::{MESSAGE_MAX, site};

/// The most target bytes a frame carries: its tail, where a module path is most specific.
const TARGET_MAX: usize = 32;
/// A rust-log body's largest size.
pub const BODY_MAX: usize = 2 + 1 + TARGET_MAX + 4 + 2 + 4 + 1 + MESSAGE_MAX;

/// The body of one rust-log frame:
/// `[RUST_LOG][level][target: len + ≤32 bytes][file u32][file len u16][line u32][message: len + ≤200 bytes]`.
/// `file` is the address of the call's static file name (the decoder reads it from the ELF), 0 when not static.
pub fn rust_log_body(
    out: &mut [u8; BODY_MAX],
    level: u8,
    target: &str,
    file: Option<&'static str>,
    line: u32,
    args: &fmt::Arguments,
) -> usize {
    let mut start = target.len().saturating_sub(TARGET_MAX);
    while !target.is_char_boundary(start) {
        start += 1;
    }
    let target = &target.as_bytes()[start..];
    out[0] = site::RUST_LOG;
    out[1] = level;
    out[2] = target.len() as u8;
    let mut at = 3 + target.len();
    out[3..at].copy_from_slice(target);
    let (address, length) = file.map_or((0u32, 0u16), |f| {
        (f.as_ptr() as usize as u32, f.len().min(0xffff) as u16)
    });
    for bytes in [
        &address.to_le_bytes()[..],
        &length.to_le_bytes()[..],
        &line.to_le_bytes()[..],
    ] {
        out[at..at + bytes.len()].copy_from_slice(bytes);
        at += bytes.len();
    }
    let mut message = Truncating::new(&mut out[at + 1..at + 1 + MESSAGE_MAX]);
    let _ = message.write_fmt(*args);
    let n = message.finish();
    out[at] = n as u8;
    at + 1 + n
}

fn level_code(level: log::Level) -> u8 {
    match level {
        log::Level::Error => 4,
        log::Level::Warn => 3,
        log::Level::Info => 2,
        log::Level::Debug => 1,
        log::Level::Trace => 0,
    }
}

/// Whether a record at @p level is written: within the `log` crate's maximum and at or above the `rust` channel's
/// runtime level @p rust.
fn passes(level: log::Level, max: log::LevelFilter, rust: u8) -> bool {
    level <= max && level_code(level) >= rust
}

struct Backend;

impl log::Log for Backend {
    fn enabled(&self, metadata: &log::Metadata) -> bool {
        passes(
            metadata.level(),
            log::max_level(),
            crate::dlog_channels::rust
                .level
                .load(core::sync::atomic::Ordering::Relaxed),
        )
    }

    fn log(&self, record: &log::Record) {
        if !self.enabled(record.metadata()) {
            return;
        }
        let mut body = [0u8; BODY_MAX];
        let n = rust_log_body(
            &mut body,
            level_code(record.level()),
            record.target(),
            record.file_static(),
            record.line().unwrap_or(0),
            record.args(),
        );
        super::emit(&body[..n]);
    }

    fn flush(&self) {}
}

static BACKEND: Backend = Backend;

/// Installs the backend, debug and up. Called once the event ring writes (the MMU is on): formatting may read
/// unaligned.
pub fn install() {
    if log::set_logger(&BACKEND).is_ok() {
        log::set_max_level(log::LevelFilter::Debug);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_body_holds_level_target_file_line_and_message() {
        let mut out = [0u8; BODY_MAX];
        let n = rust_log_body(
            &mut out,
            2,
            "deluge::sd",
            None,
            7,
            &format_args!("hello {}", 3),
        );
        let mut want = vec![site::RUST_LOG, 2, 10];
        want.extend_from_slice(b"deluge::sd");
        want.extend_from_slice(&[0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 7]);
        want.extend_from_slice(b"hello 3");
        assert_eq!(&out[..n], &want[..]);
    }

    #[test]
    fn the_rust_channel_s_level_gates_every_record() {
        use log::{Level, LevelFilter};
        assert!(!passes(Level::Info, LevelFilter::Trace, 3));
        assert!(passes(Level::Warn, LevelFilter::Trace, 3));
        assert!(!passes(Level::Error, LevelFilter::Trace, 5));
        assert!(!passes(Level::Debug, LevelFilter::Info, 0));
    }

    #[test]
    fn a_long_target_keeps_its_tail() {
        let mut out = [0u8; BODY_MAX];
        let target = "deluge_platform_device::storage::streaming_loader";
        rust_log_body(&mut out, 1, target, None, 0, &format_args!(""));
        assert_eq!(out[2], 32);
        assert_eq!(&out[3..35], &target.as_bytes()[target.len() - 32..]);
    }
}
