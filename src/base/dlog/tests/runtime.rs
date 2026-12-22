//! The runtime the site macros expand to: argument encoding, channel levels and the sink.

use std::sync::Mutex;

use dlog::{Arg, Body, Channel, Level, Sink};

static FRAMES: Mutex<Vec<(Vec<u8>, Option<bool>)>> = Mutex::new(Vec::new());

fn emit(body: &[u8]) {
    FRAMES.lock().unwrap().push((body.to_vec(), None));
}

fn emit_span(body: &[u8], end: bool) {
    FRAMES.lock().unwrap().push((body.to_vec(), Some(end)));
}

fn register_channel(_: &'static str, _: &'static core::sync::atomic::AtomicU8) {}

fn register_stat(_: &'static dlog::StatRecord) {}

static SINK: Sink = Sink {
    emit,
    emit_span,
    register_channel,
    register_stat,
};

#[test]
fn arguments_encode_little_endian_after_the_site() {
    let mut body = Body::new(0x1234);
    300u32.put(&mut body);
    (-2i16).put(&mut body);
    "ab".put(&mut body);
    true.put(&mut body);
    1.5f32.put(&mut body);
    assert_eq!(
        body.frame().unwrap(),
        [
            0xb4, 0x24, 0x2c, 0x01, 0, 0, 0xfe, 0xff, 2, b'a', b'b', 1, 0, 0, 0xc0, 0x3f
        ]
    );
}

#[test]
fn argument_codes_are_the_events_formats() {
    assert_eq!(
        [
            u8::CODE,
            u16::CODE,
            u32::CODE,
            u64::CODE,
            i8::CODE,
            i16::CODE,
            i32::CODE,
            i64::CODE
        ],
        [1, 2, 3, 4, 5, 6, 7, 8]
    );
    assert_eq!(
        [bool::CODE, f32::CODE, f64::CODE, <&str>::CODE],
        [9, 10, 11, 12]
    );
    assert_eq!(<&&u16>::CODE, u16::CODE);
    assert_eq!(
        usize::CODE,
        if cfg!(target_pointer_width = "64") {
            4
        } else {
            3
        }
    );
}

#[test]
fn a_long_string_is_cut_to_the_room_left() {
    let long = "x".repeat(300);
    let mut body = Body::new(16);
    long.as_str().put(&mut body);
    let frame = body.frame().unwrap();
    assert_eq!(frame.len(), Body::CAPACITY);
    assert_eq!(usize::from(frame[1]), Body::CAPACITY - 2);
    let mut short = Body::new(16);
    "ok".put(&mut short);
    assert_eq!(short.frame().unwrap(), [16, 2, b'o', b'k']);
}

#[test]
fn a_body_past_its_capacity_gives_no_frame() {
    let mut body = Body::new(16);
    for _ in 0..100 {
        u64::MAX.put(&mut body);
    }
    assert!(body.as_slice().len() <= Body::CAPACITY);
    assert!(body.frame().is_none());
}

#[test]
fn a_channel_admits_at_or_above_its_level_and_hashes_like_cpp() {
    static C: Channel = Channel::new("rust");
    assert_eq!(dlog::hash(b"rust"), 0x1d3f_bde7);
    assert_eq!(C.hash(), 0x1d3f_bde7);
    assert!(C.admits(Level::Info) && C.admits(Level::Debug) && !C.admits(Level::Trace));
    C.set_level(Level::Warn);
    assert!(!C.admits(Level::Info) && C.admits(Level::Error));
    C.set_level(Level::Off);
    assert!(!C.admits(Level::Error));
}

#[test]
fn frames_reach_the_sink_once_it_is_set() {
    dlog::emit(&[1]); // before a sink: dropped
    dlog::set_sink(&SINK);
    dlog::emit(&[2]);
    dlog::emit_span(&[3], true);
    assert_eq!(
        *FRAMES.lock().unwrap(),
        vec![(vec![2], None), (vec![3], Some(true))]
    );
}
