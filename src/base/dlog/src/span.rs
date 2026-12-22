//! Spans. A span never crosses a suspension: `span!` brackets a synchronous closure, and an instrumented future makes
//! each of its polls one span, on the track of whatever runs it.

use core::future::Future;
use core::pin::Pin;
use core::task::{Context, Poll};

use crate::{Body, Channel, Level, emit_span};

/// Ends the span whose begin site @p id wrote.
#[inline(always)]
pub fn end(id: u64) {
    if let Some(frame) = Body::new(id).frame() {
        emit_span(frame, true);
    }
}

/// A span site with no arguments, for instrumenting a future: `dlog::span_site!("storage", "read")`.
#[derive(Clone, Copy)]
pub struct SpanSite {
    id: u64,
    channel: Option<&'static Channel>,
}

impl SpanSite {
    #[doc(hidden)]
    #[must_use]
    pub const fn new(id: u64, channel: &'static Channel) -> Self {
        Self {
            id,
            channel: Some(channel),
        }
    }

    /// A site below the floor: it writes nothing.
    #[doc(hidden)]
    #[must_use]
    pub const fn off() -> Self {
        Self {
            id: 0,
            channel: None,
        }
    }

    /// Writes the begin frame when the channel admits trace; whether it did.
    fn begin(&self) -> bool {
        match self.channel {
            Some(channel) if channel.admits(Level::Trace) => match Body::new(self.id).frame() {
                Some(frame) => {
                    emit_span(frame, false);
                    true
                }
                None => false,
            },
            _ => false,
        }
    }
}

/// A future whose every poll is a span.
pub struct Instrumented<F> {
    fut: F,
    site: SpanSite,
}

impl<F: Future> Future for Instrumented<F> {
    type Output = F::Output;

    fn poll(self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<F::Output> {
        // SAFETY: `fut` is never moved out of the pinned `Instrumented`; `site` is Copy and not pinned.
        let this = unsafe { self.get_unchecked_mut() };
        let open = this.site.begin();
        // SAFETY: as above, `fut` stays where the pinned `Instrumented` holds it.
        let out = unsafe { Pin::new_unchecked(&mut this.fut) }.poll(cx);
        if open {
            end(this.site.id);
        }
        out
    }
}

/// Instruments a future: `load(path).instrument(dlog::span_site!("storage", "load")).await`.
pub trait Instrument: Future + Sized {
    /// This future, each of its polls a span of @p site.
    fn instrument(self, site: SpanSite) -> Instrumented<Self> {
        Instrumented { fut: self, site }
    }
}

impl<F: Future> Instrument for F {}
