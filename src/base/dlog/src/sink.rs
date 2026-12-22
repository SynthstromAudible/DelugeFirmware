//! Where frame bodies go: the platform registers its writer once (the device's trace ring, the host sink); before
//! that, bodies are dropped.

use core::ptr;
use core::sync::atomic::{AtomicPtr, Ordering};

/// The platform's writer.
pub struct Sink {
    /// Writes a body as one frame.
    pub emit: fn(&[u8]),
    /// Writes a span's body as one frame, appending the context byte (its top bit set on @p end).
    pub emit_span: fn(&[u8], bool),
}

static SINK: AtomicPtr<Sink> = AtomicPtr::new(ptr::null_mut());

/// Registers the platform's writer.
pub fn set_sink(sink: &'static Sink) {
    SINK.store(ptr::from_ref(sink).cast_mut(), Ordering::Release);
}

fn sink() -> Option<&'static Sink> {
    // SAFETY: only set_sink stores here, from a `&'static Sink`.
    unsafe { SINK.load(Ordering::Acquire).as_ref() }
}

/// Writes @p body as one frame, or drops it when no writer is registered.
pub fn emit(body: &[u8]) {
    if let Some(s) = sink() {
        (s.emit)(body);
    }
}

/// Writes span body @p body as one frame, or drops it when no writer is registered.
pub fn emit_span(body: &[u8], end: bool) {
    if let Some(s) = sink() {
        (s.emit_span)(body, end);
    }
}
