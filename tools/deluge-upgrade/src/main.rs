//! `deluge-upgrade <file or dir>... --out <dir> [--card <root>] [--report <file>] [--harness <path>]`
//!
//! Writes each Deluge XML song or preset (a directory is walked for `*.XML`) to `--out` as the firmware's JSON, at
//! its path relative to the input it was found under, with `.json` for its extension. `--card` is the card root the
//! files' samples are found under; `--report` keeps what could not be converted as JSON.
//!
//! A directory that is a card root (or its `SETTINGS` folder) also has its old MIDI settings converted in place:
//! `SETTINGS/MIDIDevices.XML` (or the card root's) and `SETTINGS/MIDIFollow.XML` become `SETTINGS/MIDI/`, and the XML
//! is left as it is.
//!
//! A file saved with param layers (#5425's firmware) is converted by the firmware's own reader: the host harness
//! (`--harness`, else `DELUGE_HARNESS`, else `build/cargo-harness/harness/golden_vt_render`) loads it and saves the
//! firmware's JSON (its `convert_layered` scenario). With no harness, that file is refused and the others upgrade.
#![forbid(unsafe_code)]

use deluge_upgrade::documents;
use deluge_upgrade::report::Report;
use deluge_upgrade::settings::{Reference, convert_settings};
use deluge_upgrade::tree::Node;
use deluge_upgrade::upgrade::{Context, is_layered, layered_reader_input, upgrade_bytes};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

struct Args {
    inputs: Vec<PathBuf>,
    out: PathBuf,
    card: Option<PathBuf>,
    report: Option<PathBuf>,
    harness: Option<PathBuf>,
}

fn parse_args() -> Result<Args, String> {
    let mut inputs = Vec::new();
    let (mut out, mut card, mut report, mut harness) = (None, None, None, None);
    let mut args = std::env::args_os().skip(1);
    while let Some(arg) = args.next() {
        let mut value = |flag: &str| {
            args.next()
                .map(PathBuf::from)
                .ok_or(format!("{flag} needs a path"))
        };
        match arg.to_str() {
            Some("--out") => out = Some(value("--out")?),
            Some("--card") => card = Some(value("--card")?),
            Some("--report") => report = Some(value("--report")?),
            Some("--harness") => harness = Some(value("--harness")?),
            Some(flag) if flag.starts_with("--") => return Err(format!("unknown option {flag}")),
            _ => inputs.push(PathBuf::from(arg)),
        }
    }
    let out = out.ok_or("--out is required")?;
    if inputs.is_empty() {
        return Err("no input files".into());
    }
    Ok(Args {
        inputs,
        out,
        card,
        report,
        harness,
    })
}

/// The host harness that runs the firmware's reader: `--harness`, else `DELUGE_HARNESS`, else the harness build's,
/// where one is.
fn find_harness(given: Option<&Path>) -> Option<PathBuf> {
    let path = given
        .map(Path::to_path_buf)
        .or_else(|| std::env::var_os("DELUGE_HARNESS").map(PathBuf::from))
        .unwrap_or_else(|| PathBuf::from("build/cargo-harness/harness/golden_vt_render"));
    path.is_file().then_some(path)
}

/// Converts a layered document through the firmware's reader: `harness` loads `xml` as the firmware does and saves
/// its JSON to `target`. Nothing is left at `target` when the reader refuses it.
fn convert_layered(harness: &Path, xml: &str, target: &Path) -> Result<(), String> {
    let input = std::env::temp_dir().join(format!(
        "deluge-upgrade-{}-{}.XML",
        std::process::id(),
        target
            .file_stem()
            .and_then(|s| s.to_str())
            .unwrap_or("layered")
    ));
    std::fs::write(&input, xml).map_err(|e| e.to_string())?;
    let run = std::process::Command::new(harness)
        .env("GOLDEN_SCENARIO", "convert_layered")
        .env(
            "DRV_ARGS",
            format!("{}\u{1f}{}", input.display(), target.display()),
        )
        .output();
    let _ = std::fs::remove_file(&input);
    let run = run.map_err(|e| format!("{}: {e}", harness.display()))?;
    let stdout = String::from_utf8_lossy(&run.stdout);
    let code = stdout
        .lines()
        .rev()
        .find_map(|line| line.strip_prefix("DRV-EXIT code="))
        .and_then(|code| code.trim().parse::<i32>().ok());
    if code == Some(0) && target.is_file() {
        return Ok(());
    }
    let _ = std::fs::remove_file(target);
    Err(match code {
        Some(code) => format!("the firmware's reader refused it (DRV-EXIT code={code})"),
        None => format!("the harness ended with no verdict ({})", run.status),
    })
}

fn upgrade_file(
    source: &Path,
    target: &Path,
    card: Option<&Path>,
    harness: Option<&Path>,
    report: &mut Report,
) -> Result<(), String> {
    let bytes = std::fs::read(source).map_err(|e| e.to_string())?;
    let layered = std::str::from_utf8(&bytes)
        .ok()
        .and_then(|text| Node::parse_xml(text).ok())
        .filter(is_layered);
    if let Some(mut doc) = layered {
        let harness = find_harness(harness).ok_or(
            "saved with param layers (#5425): build the host harness or pass --harness to convert it",
        )?;
        let xml = layered_reader_input(&mut doc, &mut Context::new(source, card, report));
        if let Some(parent) = target.parent() {
            std::fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        convert_layered(&harness, &xml, target)?;
        eprintln!(
            "CONVERTED {}: saved with param layers (#5425), read by the firmware's reader",
            source.display()
        );
        return Ok(());
    }
    let json = upgrade_bytes(&bytes, &mut Context::new(source, card, report))
        .map_err(|e| e.to_string())?;
    if let Some(parent) = target.parent() {
        std::fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    std::fs::write(target, json).map_err(|e| e.to_string())
}

fn main() -> ExitCode {
    let args = match parse_args() {
        Ok(args) => args,
        Err(why) => {
            eprintln!("deluge-upgrade: {why}");
            eprintln!(
                "usage: deluge-upgrade <file or dir>... --out <dir> [--card <root>] [--report <file>] [--harness <path>]"
            );
            return ExitCode::from(2);
        }
    };
    let mut report = Report::default();
    let mut failed = 0;
    for input in &args.inputs {
        if input.is_dir() {
            match convert_settings(input, Reference::bundled()) {
                Ok(settings) => {
                    if settings.already_converted {
                        eprintln!(
                            "SETTINGS {}: MIDI settings converted before; delete SETTINGS/MIDI/{} to convert them again",
                            input.display(),
                            deluge_upgrade::settings::MARKER
                        );
                    }
                    for written in settings.written {
                        eprintln!("SETTINGS {}", written.display());
                    }
                    for kept in settings.kept {
                        eprintln!("SETTINGS {}: does not read, left as it is", kept.display());
                    }
                }
                Err(why) => {
                    eprintln!("deluge-upgrade: {}: MIDI settings: {why}", input.display());
                    report.note(&input.display().to_string(), "settings", why.to_string());
                    failed += 1;
                }
            }
        }
        let found = match documents(input) {
            Ok(found) => found,
            Err(e) => {
                eprintln!("deluge-upgrade: {}: {e}", input.display());
                failed += 1;
                continue;
            }
        };
        for (source, relative) in found {
            let target = args.out.join(relative).with_extension("json");
            if let Err(why) = upgrade_file(
                &source,
                &target,
                args.card.as_deref(),
                args.harness.as_deref(),
                &mut report,
            ) {
                eprintln!("deluge-upgrade: {}: {why}", source.display());
                // Kept with the findings, so a corpus run's report names every file it could not upgrade.
                report.note(&source.display().to_string(), "document", why);
                failed += 1;
            }
        }
    }
    for finding in &report.findings {
        eprintln!(
            "REPORTED {}: {}: {}",
            finding.file, finding.conversion, finding.detail
        );
    }
    if let Some(path) = &args.report
        && let Err(e) = std::fs::write(path, report.to_json())
    {
        eprintln!("deluge-upgrade: {}: {e}", path.display());
        failed += 1;
    }
    if failed > 0 {
        ExitCode::FAILURE
    } else {
        ExitCode::SUCCESS
    }
}
