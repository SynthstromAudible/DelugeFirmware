//! deluge-events: the device's event stream decoded against its ELF, as text or JSON.

pub mod elf;
pub mod output;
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
    })
}

/// The ELF among @p dirs' files whose build id is @p id.
pub fn find_by_build_id(dirs: &[PathBuf], id: &[u8]) -> Option<PathBuf> {
    dirs.iter()
        .filter_map(|d| std::fs::read_dir(d).ok())
        .flatten()
        .filter_map(Result::ok)
        .map(|e| e.path())
        .find(|p| {
            std::fs::read(p)
                .ok()
                .and_then(|d| Elf::parse(d).ok())
                .and_then(|e| e.build_id())
                .as_deref()
                == Some(id)
        })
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
    let mut dirs = args.elf_dirs.clone();
    if let Some(archive) = std::env::var_os("DELUGE_ELF_ARCHIVE") {
        dirs.push(archive.into());
    }
    let mut decoder = Decoder::new();
    // Events before the ELF is known (no --elf, no heartbeat yet) wait for it.
    let mut waiting: Vec<Event> = Vec::new();
    let mut checked = false;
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
            if let Event::Heartbeat { build_id, .. } = &event {
                if !checked {
                    checked = true;
                    match &ctx {
                        Some(c) => {
                            let elf_id = c.elf.as_ref().and_then(Elf::build_id);
                            if elf_id.as_deref() != Some(build_id) {
                                let _ = writeln!(
                                    err,
                                    "deluge-events: the stream's build id {} is not the ELF's {}",
                                    hex(build_id),
                                    elf_id.map_or("(none)".into(), |i| hex(&i))
                                );
                            }
                        }
                        None => {
                            ctx = Some(match find_by_build_id(&dirs, build_id).map(|p| load(&p)) {
                                Some(Ok(c)) => c,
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
                }
            }
            if ctx.is_none() {
                waiting.push(event);
                continue;
            }
            let c = ctx.as_ref().expect("set above");
            for e in waiting.drain(..).chain(std::iter::once(event)) {
                let seconds = decoder.seconds(match &e {
                    Event::Log { ticks, .. }
                    | Event::Text { ticks, .. }
                    | Event::RustLog { ticks, .. }
                    | Event::Panic { ticks, .. }
                    | Event::Drop { ticks, .. }
                    | Event::Heartbeat { ticks, .. }
                    | Event::Unknown { ticks, .. } => *ticks,
                });
                if args.json {
                    let _ = writeln!(out, "{}", c.json(&e, seconds));
                } else if let Some(line) = c.text(&e, seconds, args.meta) {
                    let _ = writeln!(out, "{line}");
                } else if let Event::Drop { count, .. } = e {
                    let _ = writeln!(err, "deluge-events: {count} frames dropped");
                }
            }
        }
        let _ = out.flush();
    }
    // A stream that ended before naming its ELF still prints what it had, without records.
    let c = Context::default();
    for e in waiting {
        if let Some(line) = c.text(&e, 0.0, args.meta) {
            let _ = writeln!(out, "{line}");
        }
    }
    0
}
