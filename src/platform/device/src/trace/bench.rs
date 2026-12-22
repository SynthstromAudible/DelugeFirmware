//! The DSP bench's measure of the platform's own event sites (`deluge_trace_bench_platform`), beside the app's: the
//! bench times a run of calls of one kind with the cycle counter around it.

use core::hint::black_box;

use dlog::Level;

use crate::dlog_channels::bench;
use crate::sys::{
    DELUGE_TRACE_BENCH_COUNTER, DELUGE_TRACE_BENCH_EMPTY, DELUGE_TRACE_BENCH_LOG,
    DELUGE_TRACE_BENCH_LOG_GATED, DELUGE_TRACE_BENCH_SPAN, DELUGE_TRACE_BENCH_SPAN_GATED,
    DELUGE_TRACE_BENCH_STAT,
};

/// Makes @p calls calls of @p kind (a `DELUGE_TRACE_BENCH_*`) on the `bench` channel, set to the level the kind
/// needs and left there. `[task]`
#[unsafe(no_mangle)]
pub extern "C" fn deluge_trace_bench_platform(kind: u32, calls: u32) {
    match kind {
        DELUGE_TRACE_BENCH_EMPTY => (0..calls).for_each(|i| {
            black_box(i);
        }),
        DELUGE_TRACE_BENCH_LOG_GATED => {
            bench.set_level(Level::Info);
            (0..calls).for_each(|i| dlog::debug!("bench", "bench gated {n}", i));
        }
        DELUGE_TRACE_BENCH_SPAN_GATED => {
            bench.set_level(Level::Debug);
            (0..calls).for_each(|i| {
                dlog::span!("bench", "bench gated", || {
                    black_box(i);
                })
            });
        }
        DELUGE_TRACE_BENCH_LOG => {
            bench.set_level(Level::Trace);
            (0..calls).for_each(|i| dlog::debug!("bench", "bench log {n}", i));
        }
        DELUGE_TRACE_BENCH_SPAN => {
            bench.set_level(Level::Trace);
            (0..calls).for_each(|i| {
                dlog::span!("bench", "bench span", || {
                    black_box(i);
                })
            });
        }
        DELUGE_TRACE_BENCH_COUNTER => {
            bench.set_level(Level::Trace);
            (0..calls).for_each(|i| dlog::count!("bench", "bench counter", i));
        }
        DELUGE_TRACE_BENCH_STAT => {
            bench.set_level(Level::Trace);
            (0..calls).for_each(|i| dlog::stat!("bench", "bench stat", i));
        }
        _ => {}
    }
}

abi_pin!(deluge_trace_bench_platform);
