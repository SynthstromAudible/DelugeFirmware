//! Where the platform's Rust sites (`dlog`) write in the host app: into the C++ log sink, whose channel rules and stat
//! reports then cover Rust's channels and stats. The device's sites write through the emitter's sink; a plain host
//! build has neither, and its sites' frames are dropped.

#[cfg(all(not(target_os = "none"), feature = "host_app"))]
mod sink {
    use core::sync::atomic::AtomicU8;

    use crate::sys;

    fn emit(body: &[u8]) {
        // SAFETY: `body` is `body.len()` readable bytes.
        unsafe { sys::deluge_trace_emit(body.as_ptr(), body.len()) };
    }

    fn emit_span(body: &[u8], end: bool) {
        // SAFETY: `body` is `body.len()` readable bytes.
        unsafe { sys::deluge_trace_emit_span(body.as_ptr(), body.len(), end) };
    }

    fn register_channel(name: &'static str, level: &'static AtomicU8) {
        // SAFETY: the name and the level live for the program, and an AtomicU8 is one atomic byte.
        unsafe {
            sys::deluge_log_register_channel(
                name.as_ptr().cast(),
                name.len(),
                level.as_ptr().cast(),
            )
        };
    }

    fn register_stat(stat: &'static dlog::StatRecord) {
        // SAFETY: a StatRecord is a DelugeStat field for field, of atomics, and lives for the program.
        unsafe { sys::deluge_stat_register(core::ptr::from_ref(stat).cast_mut().cast()) };
    }

    pub static SINK: dlog::Sink = dlog::Sink {
        emit,
        emit_span,
        register_channel,
        register_stat,
    };
}

/// Points dlog at the C++ log sink. Called once at boot, before the app's first site; a plain host build has none to
/// point at.
pub fn install() {
    #[cfg(feature = "host_app")]
    dlog::set_sink(&sink::SINK);
}
