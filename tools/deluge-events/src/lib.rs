//! deluge-events: the device's event stream decoded against its ELF, as text or JSON.

pub mod elf;
pub mod output;
pub mod perfetto;
pub mod symbolize;

use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use clap::Parser;
use deluge_base_events::stream::{Decoder, Event, device_sites};

use crate::elf::Elf;
use crate::output::{Context, hex};

/// Decode a Deluge event stream (RTT up channel 0, or a saved capture) against the ELF that wrote it.
#[derive(Parser, Debug, Default)]
#[command(name = "deluge-events")]
pub struct Args {
    /// The image's ELF. Without it, the first heartbeat's build id picks one from --elf-dir.
    #[arg(long)]
    pub elf: Option<PathBuf>,
    /// Directories searched for the ELF by build id; $DELUGE_ELF_ARCHIVE is searched too.
    #[arg(long = "elf-dir")]
    pub elf_dirs: Vec<PathBuf>,
    /// One JSON object per event.
    #[arg(long)]
    pub json: bool,
    /// Show heartbeats in text mode.
    #[arg(long)]
    pub meta: bool,
    /// List the ELF's log channels, one `<hash> <name>` line each (the hash a level command names it by), and exit.
    #[arg(long)]
    pub channels: bool,
    /// Print one site's record, `<id> <kind> <channel> <level> <file>:<line> <format>` (`-` for an unknown location),
    /// and exit: the site id a halt screen shows, in hex (`0x` optional).
    #[arg(long)]
    pub site: Option<String>,
    /// Also write a Perfetto trace of the capture to PATH: spans as slices on their context's track, counters and
    /// stats (mean and max) as counter tracks, log lines as instants on a `log` track.
    #[arg(long, value_name = "PATH")]
    pub perfetto: Option<PathBuf>,
    /// The capture to read; standard input when absent or `-`.
    pub input: Option<PathBuf>,
}

/// @p path's ELF and the context it gives: its records and their locations.
pub fn load(path: &Path) -> Result<Context, String> {
    let data = std::fs::read(path).map_err(|e| format!("{}: {e}", path.display()))?;
    let elf = Elf::parse(data).map_err(|e| format!("{}: {e}", path.display()))?;
    let sites = device_sites(elf.section(".deluge.sites").unwrap_or(&[]));
    let addresses: Vec<u32> = sites.values().map(|s| s.at).collect();
    let locations = symbolize::locations(path, &addresses);
    Ok(Context {
        sites,
        locations,
        elf: Some(elf),
        elf_path: Some(path.to_path_buf()),
        data_names: Default::default(),
    })
}

/// The ELF among @p dirs' files whose build id is @p id.
pub fn find_by_build_id(dirs: &[PathBuf], id: &[u8]) -> Option<PathBuf> {
    let has_id = |p: &PathBuf| {
        std::fs::read(p)
            .ok()
            .and_then(|d| Elf::parse(d).ok())
            .and_then(|e| e.build_id())
            .as_deref()
            == Some(id)
    };
    // An archive files each ELF as `<build id>.elf` (CI's elf-archive), found without reading the rest.
    let named = format!("{}.elf", hex(id));
    dirs.iter()
        .map(|d| d.join(&named))
        .find(&has_id)
        .or_else(|| {
            dirs.iter()
                .filter_map(|d| std::fs::read_dir(d).ok())
                .flatten()
                .filter_map(Result::ok)
                .map(|e| e.path())
                .find(&has_id)
        })
}

/// The channels @p ctx's image logs on, by name: each site record's channel and the Rust `log` backend's `rust`,
/// with their hashes, then any `.deluge.channels` record whose hash none of them gives, as `(unnamed)`.
pub fn channels(ctx: &Context) -> Vec<(u32, String)> {
    use deluge_base_events::channel::channel_hash;
    let mut names: std::collections::BTreeSet<String> = ctx
        .sites
        .values()
        .filter(|s| s.kind != deluge_base_events::KIND_CONTRACT)
        .map(|s| s.site().channel.to_string())
        .collect();
    names.insert("rust".into());
    let mut found: Vec<(u32, String)> = names
        .into_iter()
        .map(|n| (channel_hash(n.as_bytes()), n))
        .collect();
    // A 32-bit image's records: a 4-byte hash, then a 4-byte level address.
    let records = ctx
        .elf
        .as_ref()
        .and_then(|e| e.section(".deluge.channels"))
        .unwrap_or(&[]);
    let mut unnamed: Vec<u32> = records
        .chunks_exact(8)
        .map(|r| u32::from_le_bytes([r[0], r[1], r[2], r[3]]))
        .filter(|h| !found.iter().any(|(f, _)| f == h))
        .collect();
    unnamed.sort_unstable();
    unnamed.dedup();
    found.extend(unnamed.into_iter().map(|h| (h, "(unnamed)".into())));
    found
}

/// A site id as the halt screen and `site_line` print it: hex, with or without `0x`. Never decimal, so an id of
/// decimal digits off a screen is not read as another site.
fn parse_id(text: &str) -> Option<u64> {
    let hex = text
        .strip_prefix("0x")
        .or_else(|| text.strip_prefix("0X"))
        .unwrap_or(text);
    u64::from_str_radix(hex, 16).ok()
}

/// Site @p id's record as one line: `<id> <kind> <channel> <level> <file>:<line> <format>`.
fn site_line(ctx: &Context, id: u64) -> Option<String> {
    let s = ctx.sites.get(&id)?;
    let kind = output::kind_name(s.kind);
    let level = deluge_base_events::LEVEL_NAMES
        .get(usize::from(s.level))
        .copied()
        .unwrap_or("?");
    let location = ctx
        .location_of(s)
        .map_or_else(|| "-".to_string(), |(file, line)| format!("{file}:{line}"));
    Some(format!(
        "{id:#x} {kind} {} {level} {location} {}",
        s.channel, s.format
    ))
}

/// Decodes @p input to @p out until it ends; diagnostics to @p err. The exit status.
pub fn run(args: &Args, mut input: impl Read, mut out: impl Write, mut err: impl Write) -> i32 {
    let mut ctx = match &args.elf {
        Some(path) => match load(path) {
            Ok(c) => Some(c),
            Err(e) => {
                let _ = writeln!(err, "deluge-events: {e}");
                return 2;
            }
        },
        None => None,
    };
    if args.channels {
        let Some(c) = &ctx else {
            let _ = writeln!(err, "deluge-events: --channels needs --elf");
            return 2;
        };
        for (hash, name) in channels(c) {
            let _ = writeln!(out, "{hash:08x} {name}");
        }
        return 0;
    }
    if let Some(text) = &args.site {
        let (Some(c), Some(path)) = (&ctx, &args.elf) else {
            let _ = writeln!(err, "deluge-events: --site needs --elf");
            return 2;
        };
        let Some(id) = parse_id(text) else {
            let _ = writeln!(err, "deluge-events: {text} is not a site id");
            return 2;
        };
        let Some(line) = site_line(c, id) else {
            let _ = writeln!(err, "deluge-events: no site {id:#x} in {}", path.display());
            return 2;
        };
        let _ = writeln!(out, "{line}");
        return 0;
    }
    let mut dirs = args.elf_dirs.clone();
    if let Some(archive) = std::env::var_os("DELUGE_ELF_ARCHIVE") {
        dirs.push(archive.into());
    }
    let mut decoder = Decoder::new();
    if let Some(c) = &ctx {
        decoder.set_records(c.sites.keys().copied());
    }
    // Log events before the ELF is known (no --elf, no heartbeat yet) wait for it, and what follows them waits too,
    // to keep the order.
    let mut waiting: Vec<Event> = Vec::new();
    // The build id the stream last named: a heartbeat naming another means another image is running.
    let mut stream_id: Option<Vec<u8>> = None;
    let no_elf = Context::default();
    let mut trace = args.perfetto.as_ref().map(|_| perfetto::Writer::new());
    let mut buf = [0u8; 4096];
    loop {
        let n = match input.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => n,
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(e) => {
                let _ = writeln!(err, "deluge-events: {e}");
                return 1;
            }
        };
        for event in decoder.feed(&buf[..n]) {
            // A stream that carries its records (the simulator's) needs no ELF: a heartbeat with no build id names
            // none, and each record joins the context before the frames that name it.
            if let Event::Heartbeat { build_id, .. } = &event
                && build_id.is_empty()
                && args.elf.is_none()
            {
                ctx.get_or_insert_with(Context::default);
            } else if let Event::Heartbeat { build_id, .. } = &event
                && stream_id.as_deref() != Some(build_id)
            {
                stream_id = Some(build_id.clone());
                // A host stream names no build: its records come inline, so there is no ELF to match.
                if args.elf.is_some() && !build_id.is_empty() {
                    let elf_id = ctx
                        .as_ref()
                        .and_then(|c| c.elf.as_ref())
                        .and_then(Elf::build_id);
                    if elf_id.as_deref() != Some(build_id) {
                        let _ = writeln!(
                            err,
                            "deluge-events: the stream's build id {} is not the ELF's {}",
                            hex(build_id),
                            elf_id.map_or("(none)".into(), |i| hex(&i))
                        );
                    }
                } else {
                    // The first image, or one flashed while the stream ran: its ELF from the archive.
                    ctx = Some(match find_by_build_id(&dirs, build_id).map(|p| load(&p)) {
                        Some(Ok(c)) => {
                            decoder.set_records(c.sites.keys().copied());
                            c
                        }
                        _ => {
                            let _ = writeln!(
                                err,
                                "deluge-events: no ELF with build id {} found",
                                hex(build_id)
                            );
                            Context::default()
                        }
                    });
                }
            }
            if let Event::Record { id, site, .. } = &event {
                ctx.get_or_insert_with(Context::default)
                    .sites
                    .insert(*id, site.clone());
            }
            let ready =
                ctx.is_some() || (waiting.is_empty() && !matches!(event, Event::Log { .. }));
            if !ready {
                waiting.push(event);
                continue;
            }
            let c = ctx.as_ref().unwrap_or(&no_elf);
            for e in waiting.drain(..).chain(std::iter::once(event)) {
                if let Some(t) = &mut trace {
                    trace_event(t, c, &decoder, &e);
                }
                if let Err(e) = print(args, c, &decoder, &e, &mut out, &mut err) {
                    // A reader that has gone (a closed pipe) ends the run.
                    return if e.kind() == std::io::ErrorKind::BrokenPipe {
                        0
                    } else {
                        1
                    };
                }
            }
        }
        if out.flush().is_err() {
            return 0;
        }
    }
    // A stream that ended before naming its ELF still prints what it had, without records.
    for e in waiting {
        if let Some(t) = &mut trace {
            trace_event(t, &no_elf, &decoder, &e);
        }
        if print(args, &no_elf, &decoder, &e, &mut out, &mut err).is_err() {
            break;
        }
    }
    if let (Some(t), Some(path)) = (trace, &args.perfetto)
        && let Err(e) = std::fs::write(path, t.finish())
    {
        let _ = writeln!(err, "deluge-events: {}: {e}", path.display());
        return 1;
    }
    0
}

/// Adds @p e to the Perfetto trace @p t: a span's frame as a slice's begin or end, a counter's or stat's as samples,
/// a log line, text line, Rust log or panic as an instant.
fn trace_event(t: &mut perfetto::Writer, c: &Context, decoder: &Decoder, e: &Event) {
    use deluge_base_events::render::{span_parts, stat_parts};
    use deluge_base_events::{KIND_COUNTER, KIND_SPAN, KIND_STAT, Value, decode_args, render_text};
    use perfetto::Sample;
    let ns = |ticks: u64| {
        (u128::from(ticks) * 1_000_000_000 / u128::from(decoder.tick_hz.max(1))) as u64
    };
    match e {
        Event::Log { ticks, id, args } => {
            let Some(s) = c.sites.get(id) else {
                return;
            };
            let site = s.site();
            match s.kind {
                KIND_SPAN => match span_parts(args) {
                    Some((_, context, true)) => t.slice_end(context, ns(*ticks)),
                    Some((_, context, false)) => {
                        t.slice_begin(context, ns(*ticks), &render_text(&site, args));
                    }
                    None => {}
                },
                KIND_COUNTER => {
                    let value = match decode_args(&s.arg_types, args).as_deref() {
                        Some([Value::U(n)]) => {
                            i64::try_from(*n).map_or(Sample::Double(*n as f64), Sample::Int)
                        }
                        Some([Value::I(n)]) => Sample::Int(*n),
                        Some([Value::F(f)]) => Sample::Double(*f),
                        Some([Value::Bool(b)]) => Sample::Int(i64::from(*b)),
                        _ => return,
                    };
                    t.counter(&format!("{} {}", s.channel, s.format), ns(*ticks), value);
                }
                KIND_STAT => {
                    if let Some((count, _, max, sum)) = stat_parts(args) {
                        let mean = if count == 0 {
                            0.0
                        } else {
                            sum as f64 / f64::from(count)
                        };
                        let name = format!("{} {}", s.channel, s.format);
                        t.counter(&format!("{name} mean"), ns(*ticks), Sample::Double(mean));
                        t.counter(
                            &format!("{name} max"),
                            ns(*ticks),
                            Sample::Int(i64::from(max)),
                        );
                    }
                }
                _ => t.instant(ns(*ticks), &render_text(&site, args)),
            }
        }
        Event::Text { ticks, line } => t.instant(ns(*ticks), line),
        Event::RustLog { ticks, message, .. } => t.instant(ns(*ticks), message),
        Event::Panic { ticks, message } => t.instant(ns(*ticks), &format!("PANIC: {message}")),
        // Frames were lost here: a slice open now may have ended among them, and an end after this point must not
        // close a slice begun before.
        Event::Drop { ticks, .. } | Event::Resync { ticks, .. } => t.end_all(ns(*ticks)),
        Event::IrqSlot { slot, irq, .. } => t.name_context(*slot, &format!("irq {irq}")),
        Event::Task {
            ticks,
            executor,
            task,
            what,
        } => {
            use deluge_base_events::stream::TaskEvent;
            match what {
                TaskEvent::Ready => t.task_ready(&c.data_name(*task), ns(*ticks)),
                TaskEvent::Begin => {
                    t.task_begin(&c.data_name(*executor), &c.data_name(*task), ns(*ticks));
                }
                TaskEvent::End | TaskEvent::Gone => t.task_end(&c.data_name(*task), ns(*ticks)),
                // An idle carries no task (its id is 0).
                TaskEvent::New | TaskEvent::Idle => {}
            }
        }
        _ => {}
    }
}

/// Writes @p e as @p args asks: JSON, a text line, or (a drop in text mode) a note on @p err.
fn print(
    args: &Args,
    c: &Context,
    decoder: &Decoder,
    e: &Event,
    out: &mut impl Write,
    err: &mut impl Write,
) -> std::io::Result<()> {
    let seconds = decoder.seconds(match e {
        Event::Log { ticks, .. }
        | Event::Text { ticks, .. }
        | Event::RustLog { ticks, .. }
        | Event::Panic { ticks, .. }
        | Event::Backtrace { ticks, .. }
        | Event::Drop { ticks, .. }
        | Event::Heartbeat { ticks, .. }
        | Event::Record { ticks, .. }
        | Event::IrqSlot { ticks, .. }
        | Event::Task { ticks, .. }
        | Event::Resync { ticks, .. } => *ticks,
    });
    if args.json {
        writeln!(out, "{}", c.json(e, seconds))
    } else if let Some(line) = c.text(e, seconds, args.meta) {
        writeln!(out, "{line}")
    } else if let Event::Drop { count, .. } = e {
        writeln!(err, "deluge-events: {count} frames dropped")
    } else if let Event::Resync { bytes, .. } = e {
        writeln!(
            err,
            "deluge-events: {bytes} bytes passed over to find the next whole frame"
        )
    } else {
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::parse_id;

    #[test]
    fn a_site_id_is_hex_with_or_without_its_prefix() {
        assert_eq!(parse_id("5f0"), Some(0x5f0));
        assert_eq!(parse_id("0x5f0"), Some(0x5f0));
        assert_eq!(parse_id("0X5F0"), Some(0x5f0));
        assert_eq!(parse_id("1240"), Some(0x1240));
        assert_eq!(parse_id("site"), None);
    }
}
