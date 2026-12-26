//! The event stream: the frames the device writes into RTT up channel 0 for `deluge-events` to decode. C++ call sites
//! reach it through `deluge_trace_emit`; text, Rust `log` calls and panics through the reserved sites here.

#[cfg(all(target_os = "none", feature = "floor-trace"))]
mod bench;
pub mod channels;
pub mod dlog_sink;
pub mod drain;
pub mod irq;
pub mod log_backend;
pub mod stats;
#[cfg(feature = "executor-trace")]
pub mod tasks;
pub mod truncate;
pub mod writer;

#[cfg(all(target_os = "none", feature = "rtt"))]
mod device;
#[cfg(all(target_os = "none", feature = "rtt"))]
pub use device::{Masked, drain, emit, heartbeat, init, now, ready};

/// Without a ring (host builds, or a device build without `rtt`), frames go nowhere.
#[cfg(not(all(target_os = "none", feature = "rtt")))]
pub fn emit(_body: &[u8]) {}

/// Without a ring there is nothing to drain.
#[cfg(not(all(target_os = "none", feature = "rtt")))]
pub fn drain(_out: &mut [u8]) -> usize {
    0
}

/// The stream's clock; 0 without a ring.
#[cfg(not(all(target_os = "none", feature = "rtt")))]
pub fn now() -> u64 {
    0
}

/// A span frame's body: @p body with the caller's context id appended (its interrupt's slot inside a handler, else
/// its tier; its top bit set on the end frame). None when @p body leaves no room for it.
pub fn span_body(body: &[u8], end: bool) -> Option<([u8; writer::MAX_FRAME], usize)> {
    let mut out = [0u8; writer::MAX_FRAME];
    if body.len() >= out.len() {
        return None;
    }
    out[..body.len()].copy_from_slice(body);
    let context = irq::current().unwrap_or(crate::tier::current() as u8);
    out[body.len()] = context | if end { 0x80 } else { 0 };
    Some((out, body.len() + 1))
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

/// The body of a panic frame: `[PANIC][message: len + ≤MESSAGE_MAX bytes]`. Its length.
pub fn panic_body(
    out: &mut [u8; 2 + writer::MESSAGE_MAX],
    message: &dyn core::fmt::Display,
) -> usize {
    use core::fmt::Write;
    out[0] = writer::site::PANIC;
    let mut t = truncate::Truncating::new(&mut out[2..]);
    let _ = write!(t, "{message}");
    let n = t.finish();
    out[1] = n as u8;
    2 + n
}

/// Writes a panic's message (at most MESSAGE_MAX bytes) as a panic frame.
pub fn panic(info: &core::panic::PanicInfo) {
    let mut body = [0u8; 2 + writer::MESSAGE_MAX];
    let n = panic_body(&mut body, info);
    emit(&body[..n]);
}

#[cfg(test)]
mod tests {
    use deluge_events_decode::stream::{Decoder, Event};

    #[test]
    fn a_span_body_ends_with_the_callers_tier_and_its_end_bit() {
        let _audio = crate::tier::enter(crate::tier::Tier::Audio);
        let (body, n) = super::span_body(&[0x40], false).unwrap();
        assert_eq!(&body[..n], &[0x40, 2]);
        let (body, n) = super::span_body(&[0x40], true).unwrap();
        assert_eq!(&body[..n], &[0x40, 0x82]);
        drop(_audio);
        let (body, n) = super::span_body(&[0x40], false).unwrap();
        assert_eq!(&body[..n], &[0x40, 0]);
        assert!(super::span_body(&[0; super::writer::MAX_FRAME], false).is_none());
    }

    use super::log_backend::{BODY_MAX, rust_log_body};
    use super::writer::{MESSAGE_MAX, TEXT_CHUNK, Writer, heartbeat_body, text_body};

    /// Runs @p emit's frames through a writer into bytes; frames @p refuse names (by order) are not taken.
    fn stream(refuse: &[usize], emit: impl FnOnce(&mut dyn FnMut(u64, &[u8]))) -> Vec<u8> {
        let mut w = Writer::new();
        w.set_ready();
        let mut out = Vec::new();
        let mut n = 0;
        emit(&mut |now, body| {
            w.emit(|| now, body, &mut |frame: &[u8]| {
                let take = !refuse.contains(&n);
                n += 1;
                if take {
                    out.extend_from_slice(frame);
                }
                take
            });
        });
        out
    }

    #[test]
    fn the_decoder_reads_what_the_writer_writes() {
        let bytes = stream(&[3], |emit| {
            let mut hb = [0u8; 64];
            let n = heartbeat_body(&mut hb, &[0xab, 0xcd], 1000, 0, 0);
            emit(0, &hb[..n]);
            let mut text = [0u8; 2 + TEXT_CHUNK];
            let n = text_body(&mut text, b"hello\n");
            // 300 ticks on: a two-byte Δt.
            emit(300, &text[..n]);
            let mut log = [0u8; BODY_MAX];
            let n = rust_log_body(&mut log, 2, "a::b", None, 7, &format_args!("n={}", 3));
            emit(400, &log[..n]);
            let mut panic = [0u8; 2 + MESSAGE_MAX];
            // Refused: the next frame written reports it.
            let n = super::panic_body(&mut panic, &"lost");
            emit(500, &panic[..n]);
            let n = super::panic_body(&mut panic, &"boom");
            // Far on: a Δt of many LEB128 bytes.
            emit(1 << 40, &panic[..n]);
            let n = text_body(&mut text, b"z\n");
            emit((1 << 40) + 9, &text[..n]);
        });
        let events = Decoder::new().feed(&bytes);
        assert_eq!(
            events,
            vec![
                Event::Heartbeat {
                    ticks: 0,
                    build_id: vec![0xab, 0xcd],
                    tick_hz: 1000,
                    drops: 0
                },
                Event::Text {
                    ticks: 300,
                    line: "hello".into()
                },
                Event::RustLog {
                    ticks: 400,
                    level: 2,
                    target: "a::b".into(),
                    file: 0,
                    file_len: 0,
                    line: 7,
                    message: "n=3".into()
                },
                Event::Drop {
                    ticks: 1 << 40,
                    count: 1
                },
                Event::Panic {
                    ticks: 1 << 40,
                    message: "boom".into()
                },
                Event::Text {
                    ticks: (1 << 40) + 9,
                    line: "z".into()
                },
            ]
        );
    }
}
