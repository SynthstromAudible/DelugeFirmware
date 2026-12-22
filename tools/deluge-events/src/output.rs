//! One event as a text line or a JSON object.

use std::cell::RefCell;
use std::collections::{BTreeMap, HashMap};
use std::fmt::Write;
use std::path::PathBuf;

use deluge_base_events::stream::{DeviceSite, Event, TaskEvent};
use deluge_base_events::{
    KIND_CONTRACT, KIND_COUNTER, KIND_SPAN, KIND_STAT, LEVEL_NAMES, event_name, json_string,
    render_json, render_text,
};

use crate::elf::Elf;
use crate::symbolize::{self, Frame};

/// What an event is read against: the ELF's records, their locations, the ELF for Rust file names, and its path for
/// symbolizing a backtrace.
#[derive(Default)]
pub struct Context {
    pub sites: BTreeMap<u64, DeviceSite>,
    pub locations: HashMap<u32, (String, u32)>,
    pub elf: Option<Elf>,
    pub elf_path: Option<PathBuf>,
    /// The data symbols named so far (Embassy tasks and executors), by address.
    pub data_names: RefCell<HashMap<u32, String>>,
}

impl Context {
    /// The name of the data at @p address (an Embassy task's pool by its task, an executor by its static): the ELF's
    /// symbol, asked once; its address in hex with no ELF or no symbol.
    pub fn data_name(&self, address: u32) -> String {
        if let Some(name) = self.data_names.borrow().get(&address) {
            return name.clone();
        }
        let name = self
            .elf_path
            .as_deref()
            .and_then(|elf| symbolize::data_names(elf, &[address]).remove(&address))
            .map_or_else(
                || format!("{address:#010x}"),
                |symbol| symbolize::short_data_name(&symbol).to_owned(),
            );
        self.data_names.borrow_mut().insert(address, name.clone());
        name
    }

    /// @p site's file and line: the record's own when it carries them, else its symbolized address.
    pub fn location_of<'a>(&'a self, site: &'a DeviceSite) -> Option<(&'a str, u32)> {
        site.location
            .as_ref()
            .or_else(|| self.locations.get(&site.at))
            .map(|(file, line)| (file.as_str(), *line))
    }
}

/// A backtrace's PC as the address to symbolize: a return address is past its call, so the call is the byte before;
/// a scan's first PC is the fault's own.
fn call_of(pc: u32, index: usize, scanned: bool) -> u32 {
    if scanned && index == 0 {
        pc
    } else {
        pc.saturating_sub(1)
    }
}

fn level_upper(level: u8) -> String {
    LEVEL_NAMES
        .get(usize::from(level))
        .copied()
        .unwrap_or("?")
        .to_ascii_uppercase()
}

/// A site kind's name in JSON's `kind`: tools count log lines by `"log"`, so every other kind has its own.
pub fn kind_name(kind: u8) -> &'static str {
    match kind {
        KIND_CONTRACT => "contract",
        KIND_SPAN => "span",
        KIND_COUNTER => "counter",
        KIND_STAT => "stat",
        _ => "log",
    }
}

fn level_name(level: u8) -> &'static str {
    LEVEL_NAMES.get(usize::from(level)).copied().unwrap_or("?")
}

impl Context {
    /// Each of @p pcs's frames, innermost first; empty where the ELF does not say.
    fn backtrace_frames(&self, pcs: &[u32], scanned: bool) -> Vec<Vec<Frame>> {
        let calls: Vec<u32> = pcs
            .iter()
            .enumerate()
            .map(|(i, &pc)| call_of(pc, i, scanned))
            .collect();
        let mut found = self
            .elf_path
            .as_deref()
            .map_or_else(HashMap::new, |elf| symbolize::frames(elf, &calls));
        calls
            .iter()
            .map(|c| found.remove(c).unwrap_or_default())
            .collect()
    }

    /// A backtrace as text: a header line, then a line per PC and one per function inlined at it.
    fn backtrace_text(&self, seconds: f64, scanned: bool, truncated: bool, pcs: &[u32]) -> String {
        let mut text = format!(
            "{seconds:.6} BACKTRACE ({}{})",
            if scanned {
                "probable frames, a stack scan"
            } else {
                "unwound"
            },
            if truncated { ", truncated" } else { "" }
        );
        for (i, (pc, frames)) in pcs
            .iter()
            .zip(self.backtrace_frames(pcs, scanned))
            .enumerate()
        {
            let _ = write!(text, "\n  #{i} {pc:#010x}");
            for (j, f) in frames.iter().enumerate() {
                if j > 0 {
                    text.push_str("\n     (inlined into)");
                }
                let _ = write!(text, " {} {}:{}", f.function, f.file, f.line);
            }
        }
        text
    }

    fn rust_file(&self, file: u32, len: u16) -> Option<String> {
        let bytes = self.elf.as_ref()?.read(file, usize::from(len))?;
        Some(String::from_utf8_lossy(bytes).into_owned())
    }

    /// The text line for @p event at @p seconds; None for what text mode leaves out (drops go to stderr, heartbeats
    /// show only with `meta`).
    pub fn text(&self, event: &Event, seconds: f64, meta: bool) -> Option<String> {
        Some(match event {
            Event::Text { line, .. } => line.clone(),
            Event::RustLog {
                level,
                target,
                message,
                ..
            } => format!("{:<5} [{target}] {message}", level_upper(*level)),
            Event::Panic { message, .. } => format!("PANIC: {message}"),
            Event::Backtrace {
                scanned,
                truncated,
                pcs,
                ..
            } => self.backtrace_text(seconds, *scanned, *truncated, pcs),
            Event::Log { id, args, .. } => match self.sites.get(id) {
                // A span's frames come two per slice: text shows them only with `meta`.
                Some(s) if s.kind == KIND_SPAN => {
                    if !meta {
                        return None;
                    }
                    let end = deluge_base_events::render::span_parts(args).is_some_and(|p| p.2);
                    if end {
                        format!("{seconds:.6} SPAN  [{}] <", s.channel)
                    } else {
                        format!(
                            "{seconds:.6} SPAN  [{}] {} >",
                            s.channel,
                            render_text(&s.site(), args)
                        )
                    }
                }
                Some(s) if s.kind == KIND_COUNTER || s.kind == KIND_STAT => format!(
                    "{seconds:.6} {:<5} [{}] {}",
                    if s.kind == KIND_COUNTER {
                        "COUNT"
                    } else {
                        "STAT"
                    },
                    s.channel,
                    render_text(&s.site(), args)
                ),
                Some(s) => {
                    let mut line = if s.kind == KIND_CONTRACT {
                        format!("{seconds:.6} CONTRACT {}", render_text(&s.site(), args))
                    } else {
                        format!(
                            "{seconds:.6} {:<5} [{}] {}",
                            level_upper(s.level),
                            s.channel,
                            render_text(&s.site(), args)
                        )
                    };
                    if let Some((file, l)) = self.location_of(s) {
                        let _ = write!(line, " ({file}:{l})");
                    }
                    line
                }
                None => format!("{seconds:.6} <no record for site {id:#x}>"),
            },
            Event::Heartbeat {
                build_id,
                tick_hz,
                drops,
                ..
            } if meta => {
                format!(
                    "{seconds:.6} heartbeat build {} at {tick_hz} Hz, {drops} dropped",
                    hex(build_id)
                )
            }
            Event::Record { id, site, .. } if meta => {
                format!(
                    "{seconds:.6} record {id:#x} [{}] {}",
                    site.channel, site.format
                )
            }
            Event::IrqSlot { slot, irq, .. } if meta => {
                format!("{seconds:.6} context {slot} is irq {irq}")
            }
            // An executor's idle names no task.
            Event::Task {
                executor,
                what: TaskEvent::Idle,
                ..
            } if meta => format!("{seconds:.6} task idle on {}", self.data_name(*executor)),
            Event::Task {
                executor,
                task,
                what,
                ..
            } if meta => format!(
                "{seconds:.6} task {} {} on {}",
                what.name(),
                self.data_name(*task),
                self.data_name(*executor)
            ),
            Event::Heartbeat { .. }
            | Event::Drop { .. }
            | Event::Resync { .. }
            | Event::Record { .. }
            | Event::IrqSlot { .. }
            | Event::Task { .. } => return None,
        })
    }

    /// @p event as one JSON object.
    pub fn json(&self, event: &Event, seconds: f64) -> String {
        fn key_str(o: &mut String, key: &str, value: &str) {
            let _ = write!(o, ",\"{key}\":");
            json_string(o, value);
        }
        let mut o = format!("{{\"t\":{seconds:.6}");
        match event {
            Event::Log { id, args, .. } => match self.sites.get(id) {
                Some(s) => {
                    let kind = kind_name(s.kind);
                    let _ = write!(o, ",\"kind\":\"{kind}\",\"site\":{id}");
                    // A counter's or stat's format is its name: the key its readers group samples by.
                    if s.kind == KIND_COUNTER || s.kind == KIND_STAT {
                        key_str(&mut o, "name", &s.format);
                    }
                    if let Some((file, line)) = self.location_of(s) {
                        key_str(&mut o, "file", file);
                        let _ = write!(o, ",\"line\":{line}");
                    }
                    // render_json's keys, spliced in after ours; the common tail closes the object.
                    let body = render_json(&s.site(), args);
                    let keys = body.strip_prefix('{').unwrap_or(&body);
                    let _ = write!(o, ",{}", keys.strip_suffix('}').unwrap_or(keys));
                }
                None => {
                    let _ = write!(o, ",\"kind\":\"log\",\"site\":{id}");
                }
            },
            Event::Text { line, .. } => {
                o.push_str(",\"kind\":\"text\"");
                key_str(&mut o, "text", line);
            }
            Event::RustLog {
                level,
                target,
                file,
                file_len,
                line,
                message,
                ..
            } => {
                o.push_str(",\"kind\":\"rust-log\"");
                key_str(&mut o, "level", level_name(*level));
                if let Some(name) = event_name(message) {
                    key_str(&mut o, "event", name);
                }
                key_str(&mut o, "target", target);
                if let Some(f) = self.rust_file(*file, *file_len) {
                    key_str(&mut o, "file", &f);
                }
                let _ = write!(o, ",\"line\":{line}");
                key_str(&mut o, "text", message);
            }
            Event::Panic { message, .. } => {
                o.push_str(",\"kind\":\"panic\"");
                key_str(&mut o, "text", message);
            }
            Event::Backtrace {
                scanned,
                truncated,
                pcs,
                ..
            } => {
                let _ = write!(
                    o,
                    ",\"kind\":\"backtrace\",\"event\":\"BACKTRACE\",\"scanned\":{scanned},\"truncated\":{truncated},\"frames\":["
                );
                for (i, (pc, frames)) in pcs
                    .iter()
                    .zip(self.backtrace_frames(pcs, *scanned))
                    .enumerate()
                {
                    if i > 0 {
                        o.push(',');
                    }
                    let _ = write!(o, "{{\"pc\":{pc}");
                    // The innermost frame is the one the PC is in; the rest are the functions it is inlined into.
                    if let Some((first, outer)) = frames.split_first() {
                        key_str(&mut o, "function", &first.function);
                        key_str(&mut o, "file", &first.file);
                        let _ = write!(o, ",\"line\":{},\"inlined_into\":[", first.line);
                        for (j, f) in outer.iter().enumerate() {
                            if j > 0 {
                                o.push(',');
                            }
                            o.push_str("{\"function\":");
                            json_string(&mut o, &f.function);
                            o.push_str(",\"file\":");
                            json_string(&mut o, &f.file);
                            let _ = write!(o, ",\"line\":{}}}", f.line);
                        }
                        o.push(']');
                    }
                    o.push('}');
                }
                o.push(']');
            }
            Event::Drop { count, .. } => {
                let _ = write!(o, ",\"kind\":\"drop\",\"count\":{count}");
            }
            Event::IrqSlot { slot, irq, .. } => {
                let _ = write!(o, ",\"kind\":\"irq_slot\",\"slot\":{slot},\"irq\":{irq}");
            }
            Event::Task {
                executor,
                task,
                what,
                ..
            } => {
                let _ = write!(
                    o,
                    ",\"kind\":\"task\",\"what\":\"{}\",\"executor\":{executor},\"task\":{task}",
                    what.name()
                );
                key_str(&mut o, "executor_name", &self.data_name(*executor));
                if *what != TaskEvent::Idle {
                    key_str(&mut o, "task_name", &self.data_name(*task));
                }
            }
            Event::Heartbeat {
                build_id,
                tick_hz,
                drops,
                ..
            } => {
                let _ = write!(
                    o,
                    ",\"kind\":\"heartbeat\",\"build_id\":\"{}\",\"tick_hz\":{tick_hz},\"drops\":{drops}",
                    hex(build_id)
                );
            }
            Event::Resync { bytes, .. } => {
                let _ = write!(o, ",\"kind\":\"resync\",\"bytes\":{bytes}");
            }
            Event::Record { id, site, .. } => {
                let _ = write!(o, ",\"kind\":\"record\",\"site\":{id}");
                key_str(&mut o, "channel", &site.channel);
                key_str(&mut o, "format", &site.format);
            }
        }
        // The text-mode line, so a reader shows an event without rendering it again.
        if let Some(line) = self.text(event, seconds, false) {
            key_str(&mut o, "display", &line);
        }
        o.push('}');
        o
    }
}

/// @p bytes as lowercase hex.
pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn context() -> Context {
        let mut c = Context::default();
        c.sites.insert(
            16,
            DeviceSite {
                at: 0x100,
                kind: 1,
                level: 2,
                arg_types: vec![3],
                channel: "audio".into(),
                format: "n={n}".into(),
                location: None,
            },
        );
        c.locations.insert(0x100, ("src/a.cpp".into(), 12));
        c
    }

    #[test]
    fn a_records_own_location_wins_over_symbolizing_its_address() {
        let mut c = context();
        c.sites.get_mut(&16).unwrap().location = Some(("src/lib.rs".into(), 7));
        let event = Event::Log {
            ticks: 0,
            id: 16,
            args: vec![5, 0, 0, 0],
        };
        assert!(
            c.text(&event, 0.0, false)
                .unwrap()
                .ends_with("(src/lib.rs:7)"),
            "{:?}",
            c.text(&event, 0.0, false)
        );
        assert!(
            c.json(&event, 0.0)
                .contains("\"file\":\"src/lib.rs\",\"line\":7")
        );
    }

    #[test]
    fn text_mode_prints_the_tools_line_forms() {
        let c = context();
        assert_eq!(
            c.text(
                &Event::Text {
                    ticks: 0,
                    line: "BENCH-DONE cases=3".into()
                },
                0.0,
                false
            )
            .unwrap(),
            "BENCH-DONE cases=3"
        );
        let rust = Event::RustLog {
            ticks: 0,
            level: 3,
            target: "sd".into(),
            file: 0,
            file_len: 0,
            line: 1,
            message: "slow".into(),
        };
        assert_eq!(c.text(&rust, 0.0, false).unwrap(), "WARN  [sd] slow");
        let parked = Event::RustLog {
            ticks: 0,
            level: 2,
            target: "bench".into(),
            file: 0,
            file_len: 0,
            line: 1,
            message: "BENCH-PARKED pads off".into(),
        };
        assert!(
            c.json(&parked, 0.0)
                .contains(r#""level":"info","event":"BENCH-PARKED","target":"bench""#),
            "{}",
            c.json(&parked, 0.0)
        );
        assert!(!c.json(&rust, 0.0).contains("\"event\""));
        assert_eq!(
            c.text(
                &Event::Panic {
                    ticks: 0,
                    message: "panicked at x".into()
                },
                0.0,
                false
            )
            .unwrap(),
            "PANIC: panicked at x"
        );
        assert_eq!(
            c.text(&Event::Drop { ticks: 0, count: 2 }, 0.0, false),
            None
        );
    }

    #[test]
    fn a_site_renders_with_its_location() {
        let c = context();
        let e = Event::Log {
            ticks: 0,
            id: 16,
            args: vec![5, 0, 0, 0],
        };
        assert_eq!(
            c.text(&e, 1.5, false).unwrap(),
            "1.500000 INFO  [audio] n=5 (src/a.cpp:12)"
        );
        assert_eq!(
            c.json(&e, 1.5),
            "{\"t\":1.500000,\"kind\":\"log\",\"site\":16,\"file\":\"src/a.cpp\",\"line\":12,\"channel\":\"audio\",\"level\":\"info\",\"text\":\"n=5\",\"fields\":{\"n\":5},\"display\":\"1.500000 INFO  [audio] n=5 (src/a.cpp:12)\"}"
        );
    }

    /// A function of this test binary, for the symbolizer to find.
    #[unsafe(no_mangle)]
    #[inline(never)]
    extern "C" fn deluge_events_backtrace_probe() -> u32 {
        std::hint::black_box(7)
    }

    /// The probe's address in this binary's ELF, from llvm-nm.
    fn probe_address() -> u32 {
        let _ = deluge_events_backtrace_probe();
        let nm = std::env::var_os("DELUGE_LLVM_ROOT")
            .map(|root| std::path::PathBuf::from(root).join("bin/llvm-nm"))
            .filter(|p| p.exists())
            .unwrap_or_else(|| "llvm-nm".into());
        let out = std::process::Command::new(nm)
            .arg(std::env::current_exe().unwrap())
            .output()
            .expect("llvm-nm runs");
        let text = String::from_utf8_lossy(&out.stdout);
        let line = text
            .lines()
            .find(|l| l.ends_with(" deluge_events_backtrace_probe"))
            .expect("the probe is in the symbol table");
        u32::from_str_radix(line.split(' ').next().unwrap(), 16).unwrap()
    }

    #[test]
    fn a_backtrace_names_each_pcs_function_and_line() {
        let at = probe_address();
        let c = Context {
            elf_path: Some(std::env::current_exe().unwrap()),
            ..Context::default()
        };
        // A return address two bytes into the probe: its call is the byte before, still in the probe.
        let e = Event::Backtrace {
            ticks: 0,
            scanned: false,
            truncated: true,
            pcs: vec![at + 2, 0xffff_fff0],
        };
        let text = c.text(&e, 1.0, false).unwrap();
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(lines[0], "1.000000 BACKTRACE (unwound, truncated)");
        assert!(
            lines[1].starts_with(&format!("  #0 {:#010x} ", at + 2)),
            "{text}"
        );
        // The PC's own function or, where something is inlined at it, the last line of its frame.
        let probe = lines[1..lines.len() - 1]
            .iter()
            .find(|l| l.contains(" deluge_events_backtrace_probe "))
            .unwrap_or_else(|| panic!("{text}"));
        assert!(probe.contains("output.rs:"), "{text}");
        assert_eq!(lines.last(), Some(&"  #1 0xfffffff0"));
        let json = c.json(&e, 1.0);
        assert!(
            json.contains(
                r#""kind":"backtrace","event":"BACKTRACE","scanned":false,"truncated":true"#
            ),
            "{json}"
        );
        assert!(
            json.contains(r#""function":"deluge_events_backtrace_probe","file":""#),
            "{json}"
        );
        assert!(json.contains(r#""inlined_into":["#), "{json}");
        assert!(json.contains(r#"{"pc":4294967280}]"#), "{json}");
    }

    #[test]
    fn a_scans_first_pc_is_the_faults_own() {
        assert_eq!(call_of(0x100, 0, true), 0x100);
        assert_eq!(call_of(0x100, 1, true), 0xff);
        assert_eq!(call_of(0x100, 0, false), 0xff);
    }

    #[test]
    fn reserved_events_have_their_json_kinds() {
        let c = Context::default();
        assert_eq!(
            c.json(&Event::Drop { ticks: 0, count: 2 }, 0.0),
            "{\"t\":0.000000,\"kind\":\"drop\",\"count\":2}"
        );
        assert_eq!(
            c.json(
                &Event::Heartbeat {
                    ticks: 0,
                    build_id: vec![0xab],
                    tick_hz: 9,
                    drops: 0
                },
                0.0
            ),
            "{\"t\":0.000000,\"kind\":\"heartbeat\",\"build_id\":\"ab\",\"tick_hz\":9,\"drops\":0}"
        );
    }

    fn profile_context() -> Context {
        let mut c = Context::default();
        let site = |kind: u8, format: &str, arg_types: Vec<u8>| DeviceSite {
            at: 0,
            kind,
            level: 0,
            arg_types,
            channel: "audio".into(),
            format: format.into(),
            location: None,
        };
        c.sites.insert(32, site(3, "block", vec![]));
        c.sites.insert(36, site(4, "refill queue", vec![3]));
        c.sites
            .insert(40, site(5, "voice render", vec![3, 3, 3, 4]));
        c
    }

    fn log(id: u64, args: Vec<u8>) -> Event {
        Event::Log { ticks: 0, id, args }
    }

    #[test]
    fn a_span_is_its_own_kind_and_shows_in_text_only_with_meta() {
        let c = profile_context();
        let begin = log(32, vec![2]);
        let end = log(32, vec![0x82]);
        assert_eq!(c.text(&begin, 0.0, false), None);
        assert_eq!(
            c.text(&begin, 0.0, true).unwrap(),
            "0.000000 SPAN  [audio] block >"
        );
        assert_eq!(c.text(&end, 0.0, true).unwrap(), "0.000000 SPAN  [audio] <");
        let json = c.json(&begin, 0.0);
        assert!(json.contains(r#""kind":"span""#), "{json}");
        assert!(json.contains(r#""context":2,"end":false"#), "{json}");
        assert!(!json.contains("display"), "{json}");
    }

    #[test]
    fn an_executors_idle_names_no_task() {
        let c = Context::default();
        let task = |what, task| Event::Task {
            ticks: 0,
            executor: 0x2005_de08,
            task,
            what,
        };
        assert_eq!(
            c.text(&task(TaskEvent::Idle, 0), 0.0, true).unwrap(),
            "0.000000 task idle on 0x2005de08"
        );
        assert_eq!(
            c.text(&task(TaskEvent::Begin, 0x2005_19e0), 0.0, true)
                .unwrap(),
            "0.000000 task begin 0x200519e0 on 0x2005de08"
        );
        let json = c.json(&task(TaskEvent::Idle, 0), 0.0);
        assert!(json.contains(r#""executor_name":"0x2005de08""#), "{json}");
        assert!(!json.contains("task_name"), "{json}");
    }

    #[test]
    fn counters_and_stats_are_their_own_kinds() {
        let c = profile_context();
        let counter = log(36, 7u32.to_le_bytes().to_vec());
        assert_eq!(
            c.text(&counter, 0.0, false).unwrap(),
            "0.000000 COUNT [audio] refill queue 7"
        );
        let json = c.json(&counter, 0.0);
        assert!(
            json.contains(r#""kind":"counter""#) && json.contains(r#""name":"refill queue""#),
            "{json}"
        );
        let mut p = Vec::new();
        for v in [2u32, 10, 30] {
            p.extend_from_slice(&v.to_le_bytes());
        }
        p.extend_from_slice(&40u64.to_le_bytes());
        let stat = log(40, p);
        assert_eq!(
            c.text(&stat, 0.0, false).unwrap(),
            "0.000000 STAT  [audio] voice render count=2 min=10 max=30 mean=20"
        );
        let json = c.json(&stat, 0.0);
        assert!(
            json.contains(r#""kind":"stat""#)
                && json.contains(r#""name":"voice render""#)
                && json.contains(r#""sum":40"#),
            "{json}"
        );
    }
}
