//! Addresses in source: `llvm-symbolizer --inlining`, which gives each address its frames innermost first, the last
//! the function the address is in. A call site's location is that last frame; a backtrace's PC keeps them all.

use std::collections::HashMap;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

/// `$DELUGE_LLVM_ROOT/bin/llvm-symbolizer` when set, else the one on PATH.
fn program() -> PathBuf {
    std::env::var_os("DELUGE_LLVM_ROOT")
        .map(|root| PathBuf::from(root).join("bin/llvm-symbolizer"))
        .filter(|p| p.exists())
        .unwrap_or_else(|| PathBuf::from("llvm-symbolizer"))
}

/// One frame of an address: the function and where in the source.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Frame {
    pub function: String,
    pub file: String,
    pub line: u32,
}

/// Each address's outermost location in @p elf; empty when the symbolizer cannot run.
pub fn locations(elf: &Path, addresses: &[u32]) -> HashMap<u32, (String, u32)> {
    run(elf, addresses).map_or_else(HashMap::new, |out| parse(&out, addresses))
}

/// Each address's frames in @p elf, innermost first; empty when the symbolizer cannot run.
pub fn frames(elf: &Path, addresses: &[u32]) -> HashMap<u32, Vec<Frame>> {
    run(elf, addresses).map_or_else(HashMap::new, |out| parse_frames(&out, addresses))
}

/// The data symbol each of @p addresses lies in, in @p elf; none for an address in no symbol, and empty when the
/// symbolizer cannot run.
pub fn data_names(elf: &Path, addresses: &[u32]) -> HashMap<u32, String> {
    if addresses.is_empty() {
        return HashMap::new();
    }
    let input: String = addresses.iter().map(|a| format!("DATA {a:#x}\n")).collect();
    query(elf, &["--obj"], input).map_or_else(HashMap::new, |out| parse_data(&out, addresses))
}

/// llvm-symbolizer's `DATA` answers for @p addresses: each a block of the symbol's name, its start and size, and a
/// location; `??` for an address in no symbol.
pub fn parse_data(output: &str, addresses: &[u32]) -> HashMap<u32, String> {
    output
        .split("\n\n")
        .zip(addresses)
        .filter_map(|(block, &address)| {
            let name = block.lines().next()?.trim();
            (!name.is_empty() && name != "??").then(|| (address, name.to_owned()))
        })
        .collect()
}

/// A data symbol's name as a reader knows it: an Embassy task's pool by its task function, any other by its last
/// path segment.
pub fn short_data_name(symbol: &str) -> &str {
    let mut segments = symbol.rsplit("::");
    match segments.next() {
        Some("POOL") => segments.next().unwrap_or(symbol),
        Some(last) => last,
        None => symbol,
    }
}

/// llvm-symbolizer's output for @p addresses in @p elf; None when it cannot run or there is nothing to ask.
fn run(elf: &Path, addresses: &[u32]) -> Option<String> {
    if addresses.is_empty() {
        return None;
    }
    let input: String = addresses.iter().map(|a| format!("{a:#x}\n")).collect();
    query(elf, &["--inlining", "--obj"], input)
}

/// llvm-symbolizer, run with @p args and @p elf, answering @p input; None when it cannot run.
fn query(elf: &Path, args: &[&str], input: String) -> Option<String> {
    let child = Command::new(program())
        .args(args)
        .arg(elf)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn();
    let Ok(mut child) = child else {
        return None;
    };
    // Written from a thread while the output is read here: the symbolizer answers as it reads, so with both on this
    // thread a large image fills its output pipe, it stops reading, and the write never ends.
    let writer = child.stdin.take().map(|mut stdin| {
        std::thread::spawn(move || {
            let _ = stdin.write_all(input.as_bytes());
        })
    });
    let output = child.wait_with_output();
    if let Some(w) = writer {
        let _ = w.join();
    }
    output
        .ok()
        .map(|out| String::from_utf8_lossy(&out.stdout).into_owned())
}

/// llvm-symbolizer's output for @p addresses as each address's located frames, innermost first.
pub fn parse_frames(output: &str, addresses: &[u32]) -> HashMap<u32, Vec<Frame>> {
    let mut found = HashMap::new();
    for (block, &address) in output.split("\n\n").zip(addresses) {
        let lines: Vec<&str> = block.lines().collect();
        let frames: Vec<Frame> = lines
            .chunks_exact(2)
            .filter_map(|pair| {
                let (file, line) = location(pair[1])?;
                Some(Frame {
                    function: pair[0].to_string(),
                    file,
                    line,
                })
            })
            .collect();
        if !frames.is_empty() {
            found.insert(address, frames);
        }
    }
    found
}

/// A `file:line:column` line as its file and line; None for an unknown one.
fn location(text: &str) -> Option<(String, u32)> {
    let mut parts = text.rsplitn(3, ':');
    let (_col, line, file) = (parts.next()?, parts.next()?, parts.next()?);
    let line: u32 = line.parse().ok()?;
    (file != "??" && line != 0).then(|| (file.to_string(), line))
}

/// llvm-symbolizer's output for @p addresses (one block of function/location line pairs each, blank-line separated)
/// as each address's last located frame.
pub fn parse(output: &str, addresses: &[u32]) -> HashMap<u32, (String, u32)> {
    let mut found = HashMap::new();
    for (block, &address) in output.split("\n\n").zip(addresses) {
        let located = block.lines().skip(1).step_by(2).filter_map(location);
        if let Some(outermost) = located.last() {
            found.insert(address, outermost);
        }
    }
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn many_addresses_finish() {
        // More input and output than a pipe holds; any ELF does, the test binary itself included.
        let exe = std::env::current_exe().unwrap();
        let addresses: Vec<u32> = (0..20_000u32).map(|i| 0x1000 + 4 * i).collect();
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || tx.send(super::locations(&exe, &addresses)).unwrap());
        assert!(
            rx.recv_timeout(std::time::Duration::from_secs(60)).is_ok(),
            "the symbolizer and its feeder deadlocked"
        );
    }

    #[test]
    fn each_address_keeps_its_inlined_frames_innermost_first() {
        let out = "inner()\n/src/a.h:10:3\ncaller(int)\n/src/b.cpp:42:5\n\n??\n??:0:0\n";
        let found = parse_frames(out, &[0x10, 0x20]);
        assert_eq!(
            found[&0x10],
            vec![
                Frame {
                    function: "inner()".into(),
                    file: "/src/a.h".into(),
                    line: 10
                },
                Frame {
                    function: "caller(int)".into(),
                    file: "/src/b.cpp".into(),
                    line: 42
                },
            ]
        );
        assert!(!found.contains_key(&0x20));
    }

    #[test]
    fn the_outermost_frame_locates_each_address() {
        let out =
            "inner\n/src/a.h:10:3\ncaller\n/src/b.cpp:42:5\n\nonly\n/src/c.cpp:7:1\n\n??\n??:0:0\n";
        let found = parse(out, &[0x10, 0x20, 0x30]);
        assert_eq!(found[&0x10], ("/src/b.cpp".into(), 42));
        assert_eq!(found[&0x20], ("/src/c.cpp".into(), 7));
        assert!(!found.contains_key(&0x30));
    }
}

#[cfg(test)]
mod data_tests {
    use super::*;

    #[test]
    fn a_data_symbol_is_cut_to_the_name_a_reader_knows() {
        assert_eq!(
            short_data_name("deluge_platform_device::runtime::device::heartbeat_task::POOL"),
            "heartbeat_task"
        );
        assert_eq!(
            short_data_name("deluge_platform_device::runtime::device::AUDIO_EXEC"),
            "AUDIO_EXEC"
        );
    }

    #[test]
    fn data_answers_give_each_address_its_symbol() {
        let output = "a::b::heartbeat_task::POOL\n537205216 64\nsrc/x.rs:457\n\n??\n0 0\n\n";
        let got = parse_data(output, &[0x2005_19e8, 0x10]);
        assert_eq!(
            got.get(&0x2005_19e8).map(String::as_str),
            Some("a::b::heartbeat_task::POOL")
        );
        assert_eq!(got.get(&0x10), None);
    }
}
