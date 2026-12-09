//! The permanent conformance vectors in `tests/fixtures/midi/wire_conformance/` (format: its README.md).

use std::path::{Path, PathBuf};

use deluge_midi_wire::{DinDecoder, Stamped, Ump, UsbDecoder, UsbEncoder, din_encode};

fn conformance_dir() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tests/fixtures/midi/wire_conformance")
}

fn hex(field: &str) -> u32 {
    u32::from_str_radix(field, 16).unwrap_or_else(|_| panic!("bad hex field {field:?}"))
}

fn byte(field: &str) -> u8 {
    u8::try_from(hex(field)).unwrap_or_else(|_| panic!("field {field:?} is not a byte"))
}

/// A packet written as its words joined by `.`.
fn packet(field: &str) -> Ump {
    let mut words = [0u32; 4];
    for (slot, word) in words.iter_mut().zip(field.split('.')) {
        *slot = hex(word);
    }
    Ump { words }
}

/// `<packet>@<stamp>` fields.
fn stamped(fields: &[&str]) -> Vec<Stamped> {
    fields
        .iter()
        .map(|f| {
            let (ump, stamp) = f
                .split_once('@')
                .unwrap_or_else(|| panic!("{f:?} has no @stamp"));
            Stamped {
                stamp: stamp.parse().expect("a decimal stamp"),
                ump: packet(ump),
            }
        })
        .collect()
}

fn run_din(input: &[&str]) -> Vec<Stamped> {
    let mut decoder = DinDecoder::new();
    let mut out = Vec::new();
    for (stamp, field) in (0u32..).zip(input) {
        out.extend(decoder.push(byte(field), stamp));
    }
    out
}

fn run_usb(input: &[&str]) -> Vec<Stamped> {
    let mut decoder = UsbDecoder::new();
    let mut out = Vec::new();
    for (stamp, field) in (0u32..).zip(input) {
        out.extend(decoder.push(hex(field).to_be_bytes(), stamp));
    }
    out
}

fn encode_din(input: &[&str]) -> Vec<u8> {
    input.iter().flat_map(|f| din_encode(&packet(f))).collect()
}

fn encode_usb(input: &[&str]) -> Vec<u32> {
    let mut encoder = UsbEncoder::new();
    input
        .iter()
        .flat_map(|f| encoder.push(&packet(f)))
        .map(u32::from_be_bytes)
        .collect()
}

/// One case: its input fields and its expectation's fields (after `=>`).
fn check(file: &str, line: usize, input: &[&str], expected: &[&str]) {
    let (kind, args) = input.split_first().expect("an input line");
    match *kind {
        "din" => assert_eq!(
            run_din(args),
            stamped(expected),
            "{file}:{line}: din {}",
            args.join(" ")
        ),
        "usb" => assert_eq!(
            run_usb(args),
            stamped(expected),
            "{file}:{line}: usb {}",
            args.join(" ")
        ),
        "ump" => match expected.split_first() {
            Some((&"din", bytes)) => {
                let want: Vec<u8> = bytes.iter().map(|b| byte(b)).collect();
                assert_eq!(
                    encode_din(args),
                    want,
                    "{file}:{line}: ump {} to DIN",
                    args.join(" ")
                );
            }
            Some((&"usb", packets)) => {
                let want: Vec<u32> = packets.iter().map(|p| hex(p)).collect();
                assert_eq!(
                    encode_usb(args),
                    want,
                    "{file}:{line}: ump {} to USB",
                    args.join(" ")
                );
            }
            _ => panic!("{file}:{line}: an encoder case expects din or usb"),
        },
        other => panic!("{file}:{line}: unknown input {other:?}"),
    }
}

#[test]
fn every_conformance_file_holds() {
    let mut files: Vec<PathBuf> = std::fs::read_dir(conformance_dir())
        .expect("the conformance directory")
        .map(|e| e.expect("a directory entry").path())
        .filter(|p| p.extension().is_some_and(|e| e == "txt"))
        .collect();
    files.sort();
    assert!(!files.is_empty(), "no conformance files");
    for path in &files {
        let mut cases = 0;
        let name = path.file_name().unwrap().to_string_lossy().into_owned();
        let text = std::fs::read_to_string(path).expect("a readable file");
        // The current input: its line, its fields and how many expectations it has had
        let mut current: Option<(usize, Vec<&str>, usize)> = None;
        for (number, raw) in text.lines().enumerate() {
            let fields: Vec<&str> = raw
                .split('#')
                .next()
                .unwrap_or("")
                .split_whitespace()
                .collect();
            match (fields.first(), current.as_mut()) {
                (None, _) => {}
                (Some(&"=>"), Some((line, input, seen))) => {
                    check(&name, *line, input, &fields[1..]);
                    *seen += 1;
                    cases += 1;
                }
                (Some(&"=>"), None) => {
                    panic!("{name}:{}: an expectation with no input", number + 1)
                }
                (Some(_), Some((line, _, 0))) => {
                    panic!("{name}:{line}: an input with no expectation")
                }
                (Some(_), _) => current = Some((number + 1, fields, 0)),
            }
        }
        if let Some((line, _, 0)) = current {
            panic!("{name}:{line}: an input with no expectation");
        }
        assert!(cases > 0, "{name} holds no case");
    }
}
