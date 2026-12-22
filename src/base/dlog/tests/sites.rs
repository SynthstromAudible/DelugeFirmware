//! Log sites in host form: a once-filled static record whose address is the id, gated by the channel's level.

use std::sync::Mutex;

use dlog::__private::HostSite;
use dlog::{Level, Sink};

mod dlog_channels {
    dlog::channel!(tests);
    dlog::channel!(quiet);
}

static FRAMES: Mutex<Vec<Vec<u8>>> = Mutex::new(Vec::new());
// The tests share the sink and the channels: one at a time.
static SERIAL: Mutex<()> = Mutex::new(());

fn emit(body: &[u8]) {
    FRAMES.lock().unwrap().push(body.to_vec());
}

fn emit_span(_: &[u8], _: bool) {}

fn register_channel(_: &'static str, _: &'static core::sync::atomic::AtomicU8) {}

fn register_stat(_: &'static dlog::StatRecord) {}

static SINK: Sink = Sink {
    emit,
    emit_span,
    register_channel,
    register_stat,
};

fn capture(f: impl FnOnce()) -> Vec<Vec<u8>> {
    dlog::set_sink(&SINK);
    FRAMES.lock().unwrap().clear();
    f();
    std::mem::take(&mut *FRAMES.lock().unwrap())
}

fn leb(bytes: &[u8]) -> (u64, &[u8]) {
    let (mut v, mut shift) = (0u64, 0);
    for (i, b) in bytes.iter().enumerate() {
        v |= u64::from(b & 0x7f) << shift;
        shift += 7;
        if b & 0x80 == 0 {
            return (v, &bytes[i + 1..]);
        }
    }
    panic!("unterminated LEB128");
}

fn text(p: *const u8, n: usize) -> &'static str {
    // SAFETY: the record's text fields are 'static strings and their lengths.
    unsafe { std::str::from_utf8(std::slice::from_raw_parts(p, n)).unwrap() }
}

#[test]
fn a_host_site_emits_its_record_address_and_arguments() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let line = line!() + 1;
    let frames = capture(|| dlog::info!("tests", "n={} d={count}", 7u32, -1i16));
    assert_eq!(frames.len(), 1);
    let (id, rest) = leb(&frames[0]);
    // SAFETY: a host site's id is its record's address.
    let site = unsafe { &*(id as *const HostSite) };
    assert_eq!((site.kind, site.level, site.arg_count), (1, 2, 2));
    // SAFETY: arg_types points at arg_count codes.
    assert_eq!(
        unsafe { std::slice::from_raw_parts(site.arg_types, 2) },
        [3, 6]
    );
    assert_eq!(text(site.channel, site.channel_len), "tests");
    assert_eq!(text(site.format, site.format_len), "n={} d={count}");
    assert!(text(site.file, site.file_len).ends_with("sites.rs"));
    assert_eq!(site.line, line);
    assert_eq!(rest, [7, 0, 0, 0, 0xff, 0xff]);
}

#[test]
fn a_site_keeps_one_id_and_two_sites_have_two() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let frames = capture(|| {
        for i in 0..2u8 {
            dlog::warn!("tests", "again {}", i);
        }
        dlog::warn!("tests", "again {}", 9u8);
    });
    let ids: Vec<u64> = frames.iter().map(|f| leb(f).0).collect();
    assert_eq!(ids[0], ids[1]);
    assert_ne!(ids[1], ids[2]);
}

#[test]
fn a_site_below_its_channels_level_emits_nothing_and_evaluates_no_argument() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    dlog_channels::quiet.set_level(Level::Warn);
    let mut evaluated = false;
    let frames = capture(|| {
        dlog::info!("quiet", "{}", {
            evaluated = true;
            1u8
        });
    });
    assert!(frames.is_empty() && !evaluated);
    let frames = capture(|| dlog::error!("quiet", "loud {} {}", "text", true));
    assert_eq!(leb(&frames[0]).1, [4, b't', b'e', b'x', b't', 1]);
}

#[test]
fn the_host_record_is_the_c_record_field_for_field() {
    use core::mem::{offset_of, size_of};
    use deluge_base_events::abi::DelugeEventsSite as C;
    assert_eq!(size_of::<HostSite>(), size_of::<C>());
    assert_eq!(offset_of!(HostSite, arg_types), offset_of!(C, arg_types));
    assert_eq!(offset_of!(HostSite, channel), offset_of!(C, channel));
    assert_eq!(
        offset_of!(HostSite, channel_len),
        offset_of!(C, channel_len)
    );
    assert_eq!(offset_of!(HostSite, format), offset_of!(C, format));
    assert_eq!(offset_of!(HostSite, format_len), offset_of!(C, format_len));
    assert_eq!(offset_of!(HostSite, file), offset_of!(C, file));
    assert_eq!(offset_of!(HostSite, file_len), offset_of!(C, file_len));
    assert_eq!(offset_of!(HostSite, line), offset_of!(C, line));
}
