//! Spans, instrumented futures, counters and stats in host form.

use std::future::Future;
use std::pin::Pin;
use std::sync::Mutex;
use std::sync::atomic::AtomicU8;
use std::task::{Context, Poll, RawWaker, RawWakerVTable, Waker};

use dlog::{Instrument, Sink, StatRecord};

mod dlog_channels {
    dlog::channel!(tests);
}

/// A frame body and, for a span's, whether it ends the span.
type Frame = (Vec<u8>, Option<bool>);

static FRAMES: Mutex<Vec<Frame>> = Mutex::new(Vec::new());
static CHANNELS: Mutex<Vec<&'static str>> = Mutex::new(Vec::new());
static STATS: Mutex<Vec<usize>> = Mutex::new(Vec::new());
static SERIAL: Mutex<()> = Mutex::new(());

fn emit(body: &[u8]) {
    FRAMES.lock().unwrap().push((body.to_vec(), None));
}

fn emit_span(body: &[u8], end: bool) {
    FRAMES.lock().unwrap().push((body.to_vec(), Some(end)));
}

fn register_channel(name: &'static str, _: &'static AtomicU8) {
    CHANNELS.lock().unwrap().push(name);
}

fn register_stat(stat: &'static StatRecord) {
    STATS
        .lock()
        .unwrap()
        .push(std::ptr::from_ref(stat) as usize);
}

static SINK: Sink = Sink {
    emit,
    emit_span,
    register_channel,
    register_stat,
};

fn capture_with<T>(f: impl FnOnce() -> T) -> (T, Vec<Frame>) {
    dlog::set_sink(&SINK);
    dlog_channels::tests.set_level(dlog::Level::Trace);
    FRAMES.lock().unwrap().clear();
    let out = f();
    (out, std::mem::take(&mut *FRAMES.lock().unwrap()))
}

fn ends(frames: &[Frame]) -> Vec<Option<bool>> {
    frames.iter().map(|f| f.1).collect()
}

#[derive(Default)]
struct YieldOnce(bool);

impl Future for YieldOnce {
    type Output = ();
    fn poll(mut self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<()> {
        if self.0 {
            Poll::Ready(())
        } else {
            self.0 = true;
            cx.waker().wake_by_ref();
            Poll::Pending
        }
    }
}

fn block_on<F: Future>(fut: F) -> F::Output {
    const VTABLE: RawWakerVTable =
        RawWakerVTable::new(|p| RawWaker::new(p, &VTABLE), |_| {}, |_| {}, |_| {});
    // SAFETY: the waker's functions do nothing with its null data.
    let waker = unsafe { Waker::from_raw(RawWaker::new(std::ptr::null(), &VTABLE)) };
    let mut cx = Context::from_waker(&waker);
    let mut fut = std::pin::pin!(fut);
    loop {
        if let Poll::Ready(out) = fut.as_mut().poll(&mut cx) {
            return out;
        }
    }
}

#[test]
fn a_span_brackets_its_closure_and_returns_its_value() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let (v, frames) = capture_with(|| dlog::span!("tests", "work {}", 3u8, || 40 + 2));
    assert_eq!(v, 42);
    assert_eq!(ends(&frames), [Some(false), Some(true)]);
    assert_eq!(frames[0].0.last(), Some(&3));
    assert_eq!(
        frames[0].0[..frames[1].0.len()],
        frames[1].0[..],
        "both frames name the site"
    );
}

#[test]
fn a_span_below_its_channels_level_still_runs_its_closure() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let (v, frames) = capture_with(|| {
        dlog_channels::tests.set_level(dlog::Level::Debug);
        dlog::span!("tests", "work", move || 7)
    });
    assert_eq!((v, frames.len()), (7, 0));
}

#[test]
fn an_instrumented_future_is_one_span_per_poll() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let ((), frames) = capture_with(|| {
        block_on(YieldOnce::default().instrument(dlog::span_site!("tests", "load")))
    });
    assert_eq!(
        ends(&frames),
        [Some(false), Some(true), Some(false), Some(true)]
    );
}

#[test]
fn a_counter_sample_is_one_frame_of_its_value() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let ((), frames) = capture_with(|| dlog::count!("tests", "queued", 513u16));
    assert_eq!(ends(&frames), [None]);
    assert_eq!(frames[0].0[frames[0].0.len() - 2..], [1, 2]);
}

#[test]
fn a_stat_accumulates_and_is_handed_to_the_sink_once() {
    let _serial = SERIAL
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let ((), _) = capture_with(|| {
        STATS.lock().unwrap().clear();
        for v in [5u32, 1, 9] {
            dlog::stat!("tests", "sizes", v);
        }
    });
    let stats = STATS.lock().unwrap().clone();
    assert_eq!(stats.len(), 1);
    // SAFETY: the sink was handed a 'static record.
    let s = unsafe { &*(stats[0] as *const StatRecord) }.values();
    assert_eq!((s.count, s.min, s.max, s.sum), (3, 1, 9, 15));
    assert_ne!(s.site, 0);
    assert!(CHANNELS.lock().unwrap().contains(&"tests"));
}

#[test]
fn the_stat_record_is_the_c_record_field_for_field() {
    use core::mem::{align_of, size_of};
    let word = size_of::<usize>();
    assert_eq!(size_of::<StatRecord>(), 2 * word + 24);
    assert_eq!(align_of::<StatRecord>(), 8);
}
