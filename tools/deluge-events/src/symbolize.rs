//! Call-site locations: `llvm-symbolizer --inlining`, whose last frame for an address is the outermost, the caller.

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

/// Each address's outermost location in @p elf; empty when the symbolizer cannot run.
pub fn locations(elf: &Path, addresses: &[u32]) -> HashMap<u32, (String, u32)> {
    if addresses.is_empty() {
        return HashMap::new();
    }
    let child = Command::new(program())
        .args(["--inlining", "--obj"])
        .arg(elf)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn();
    let Ok(mut child) = child else {
        return HashMap::new();
    };
    let input: String = addresses.iter().map(|a| format!("{a:#x}\n")).collect();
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
    match output {
        Ok(out) => parse(&String::from_utf8_lossy(&out.stdout), addresses),
        Err(_) => HashMap::new(),
    }
}

/// llvm-symbolizer's output for @p addresses (one block of function/location line pairs each, blank-line separated)
/// as each address's last located frame.
pub fn parse(output: &str, addresses: &[u32]) -> HashMap<u32, (String, u32)> {
    let mut found = HashMap::new();
    for (block, &address) in output.split("\n\n").zip(addresses) {
        let located = block.lines().skip(1).step_by(2).filter_map(|loc| {
            let mut parts = loc.rsplitn(3, ':');
            let (_col, line, file) = (parts.next()?, parts.next()?, parts.next()?);
            let line: u32 = line.parse().ok()?;
            (file != "??" && line != 0).then(|| (file.to_string(), line))
        });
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
    fn the_outermost_frame_locates_each_address() {
        let out =
            "inner\n/src/a.h:10:3\ncaller\n/src/b.cpp:42:5\n\nonly\n/src/c.cpp:7:1\n\n??\n??:0:0\n";
        let found = parse(out, &[0x10, 0x20, 0x30]);
        assert_eq!(found[&0x10], ("/src/b.cpp".into(), 42));
        assert_eq!(found[&0x20], ("/src/c.cpp".into(), 7));
        assert!(!found.contains_key(&0x30));
    }
}
