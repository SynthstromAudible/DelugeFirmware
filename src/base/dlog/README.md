# dlog: the platform's typed event sites

`dlog` gives Rust code the event sites C++ has in `deluge.base.log` and `deluge.base.profile`: log lines, spans,
counters and stats that write the same frames into the same event stream, so `deluge-events` decodes both and a
Perfetto trace shows both on the same tracks. A frame is the site's record id and its arguments' bytes. The record (its
kind, level, channel, format, argument types, file and line) is written once: at build time on the device, into
`.deluge.sites`, and on first use on a host.

## The sites

```rust
mod dlog_channels {
    dlog::channel!(storage);
}

dlog::info!("storage", "loaded {count} samples in {:us}", n, us);
let value = dlog::span!("storage", "begin {id}", id, || unsafe { ops.begin(chunk) });
let read_ok = ops.read(&d, buf).instrument(dlog::span_site!("storage", "read")).await;
dlog::count!("storage", "refill queue", depth);
dlog::stat!("audio_timing", "render us", us);
```

- `trace!`, `debug!`, `info!`, `warn!`, `error!`: a log line on a channel. Each placeholder in the format takes one
  argument, in order; a name inside the braces (`{count}`) is a label, and a hint after a colon (`{:x}`, `{:us}`) says
  how to show the value. The macro refuses a format whose placeholders do not match the arguments.
- `span!(channel, format, args…, || body)`: a slice around a closure, at trace. It returns the closure's value. Its
  begin frame carries the arguments; its end frame closes the slice on the same context's track.
- `span_site!(channel, name)` and `.instrument(site)` (the `Instrument` trait): a future's span. Each poll is a begin
  and an end, so the slice shows when the future ran, not when it waited. Its name is fixed: no arguments.
- `count!(channel, name, value)`: a counter track's sample, at trace.
- `stat!(channel, name, value)`: adds a `u32` sample to a stat (count, min, max and sum), which the platform reports
  and resets: at each heartbeat while the channel is at trace, or when asked (`deluge_stats_report_now`). On the
  device each `stat!` site is a record of its own in `.deluge.stats`.

A crate declares the channels its sites name in a module `dlog_channels`; a site naming another is refused at compile
time. A channel's name hashes (FNV-1a) as a C++ channel's does, so a channel of the same name in C++ is the same channel
to the level commands (`deluge_trace_set_level`, `--level` on the capture tools, `DELUGE_LOG` on a host).

## Floors and levels

The floor is a compile-time level, chosen by a feature: `floor-trace`, `floor-debug`, `floor-info`, `floor-warn`,
`floor-error` or `floor-off`. A site below it is compiled out with its record. With several features the lowest wins;
with none it is debug on the device and trace on a host, as an empty `DELUGE_LOG_FLOOR` is for C++. The build passes the
image's `DELUGE_LOG_FLOOR` to the platform crate as its floor feature (Release is `floor-off`). Spans, counters and
stats are at trace, so they are in an image only at the trace floor.

Above the floor, each channel has a runtime level, debug at boot. A log line, span or counter below it writes nothing:
a gated log line costs about 4 cycles, a gated span about 12. A stat records its sample whatever the runtime level;
only its report waits for the channel to be at trace.

## When arguments are evaluated

A log line's, span's or counter's arguments are evaluated once, in order, and only when the site is admitted (above
the floor and at or above the channel's runtime level): an expensive argument costs nothing while its channel is quiet.
A span's closure always runs, admitted or not. A stat's sample is evaluated whenever the site is compiled in, because
the stat records it at every level.

## Why a span is a closure

A span's begin and end must be in one context, with nothing else on that context's track between them. A guard held
across an `.await` would let the executor run other tasks inside the slice, and their spans would interleave with it.
A closure cannot await, and `span!` refuses an `async` block, so a synchronous span is always well nested. Async work
is an instrumented future instead, whose slices are its polls.

## The host form

On a host, a site's record is a static filled the first time the site runs (`dlog::__private::OnceSite`), since its
argument types are known only where the generic code is instantiated; the record's address is the site's id. The
platform registers a sink (`dlog::set_sink`) that hands frames to the host log sink, and channels and stats register
with it on first use, so `DELUGE_LOG` sets the Rust channels' levels and `DELUGE_EVENTS_FILE` captures their frames
with each record described inline.

## Tests

`cargo test -p dlog -p dlog-macros` covers the host form, the macros' refusals (as `compile_fail` doc tests) and the
runtime. `tools/test_dlog_device_records.py` (gate `dlog-device-records`) builds `dlog-probe` for the device and checks
the records it leaves in `.deluge.sites`, `.deluge.channels` and `.deluge.stats`.
