//! One event as a text line or a JSON object.

use std::collections::{BTreeMap, HashMap};
use std::fmt::Write;

use deluge_base_events::stream::{DeviceSite, Event};
use deluge_base_events::{
    KIND_CONTRACT, LEVEL_NAMES, event_name, json_string, render_json, render_text,
};

use crate::elf::Elf;

/// What an event is read against: the ELF's records, their locations, and the ELF for Rust file names.
#[derive(Default)]
pub struct Context {
    pub sites: BTreeMap<u64, DeviceSite>,
    pub locations: HashMap<u32, (String, u32)>,
    pub elf: Option<Elf>,
}

fn level_upper(level: u8) -> String {
    LEVEL_NAMES
        .get(usize::from(level))
        .copied()
        .unwrap_or("?")
        .to_ascii_uppercase()
}

fn level_name(level: u8) -> &'static str {
    LEVEL_NAMES.get(usize::from(level)).copied().unwrap_or("?")
}

impl Context {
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
            Event::Log { id, args, .. } => match self.sites.get(id) {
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
                    if let Some((file, l)) = self.locations.get(&s.at) {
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
            Event::Heartbeat { .. } | Event::Drop { .. } | Event::Resync { .. } => return None,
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
                    let kind = if s.kind == KIND_CONTRACT {
                        "contract"
                    } else {
                        "log"
                    };
                    let _ = write!(o, ",\"kind\":\"{kind}\",\"site\":{id}");
                    if let Some((file, line)) = self.locations.get(&s.at) {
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
            Event::Drop { count, .. } => {
                let _ = write!(o, ",\"kind\":\"drop\",\"count\":{count}");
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
            },
        );
        c.locations.insert(0x100, ("src/a.cpp".into(), 12));
        c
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
}
