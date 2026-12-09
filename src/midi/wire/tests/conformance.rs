//! The permanent conformance vectors in `tests/fixtures/midi/wire_conformance/` (format: its README.md).

use std::path::{Path, PathBuf};

use deluge_midi_wire::{DinDecoder, DinEncoder, Stamped, Ump, UsbDecoder, UsbEncoder};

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

fn encode_din(packets: &[Ump]) -> Vec<u8> {
    let mut encoder = DinEncoder::new();
    packets.iter().flat_map(|u| encoder.push(u)).collect()
}

fn encode_usb(packets: &[Ump]) -> Vec<u32> {
    let mut encoder = UsbEncoder::new();
    packets
        .iter()
        .flat_map(|u| encoder.push(u))
        .map(u32::from_be_bytes)
        .collect()
}

fn packets_of(stamped: Vec<Stamped>) -> Vec<Ump> {
    stamped.into_iter().map(|s| s.ump).collect()
}

/// One case: its input fields and its expectation's fields (after `=>`). An input kind ending in `=` runs both ways:
/// the expectation, put back through the opposite codec, must give the input.
fn check(file: &str, line: usize, input: &[&str], expected: &[&str]) {
    let (kind, args) = input.split_first().expect("an input line");
    let (kind, both_ways) = kind.strip_suffix('=').map_or((*kind, false), |k| (k, true));
    let at = format!("{file}:{line}: {kind} {}", args.join(" "));
    match kind {
        "din" => {
            let want = stamped(expected);
            assert_eq!(run_din(args), want, "{at}");
            if both_ways {
                let back: Vec<String> = encode_din(&packets_of(want))
                    .iter()
                    .map(|b| format!("{b:02X}"))
                    .collect();
                assert_eq!(back, args, "{at}: encoding the packets back");
            }
        }
        "usb" => {
            let want = stamped(expected);
            assert_eq!(run_usb(args), want, "{at}");
            if both_ways {
                let back: Vec<String> = encode_usb(&packets_of(want))
                    .iter()
                    .map(|p| format!("{p:08X}"))
                    .collect();
                assert_eq!(back, args, "{at}: encoding the packets back");
            }
        }
        "ump" => {
            let packets: Vec<Ump> = args.iter().map(|f| packet(f)).collect();
            match expected.split_first() {
                Some((&"din", bytes)) => {
                    assert_eq!(
                        encode_din(&packets),
                        bytes.iter().map(|b| byte(b)).collect::<Vec<_>>(),
                        "{at}: to DIN"
                    );
                    if both_ways {
                        // DIN has no groups: the bytes come back on group 0
                        let on_group_0: Vec<Ump> = packets
                            .iter()
                            .map(|u| Ump {
                                words: [
                                    u.words[0] & !0x0F00_0000,
                                    u.words[1],
                                    u.words[2],
                                    u.words[3],
                                ],
                            })
                            .collect();
                        assert_eq!(
                            packets_of(run_din(bytes)),
                            on_group_0,
                            "{at}: decoding the DIN bytes back"
                        );
                    }
                }
                Some((&"usb", words)) => {
                    assert_eq!(
                        encode_usb(&packets),
                        words.iter().map(|p| hex(p)).collect::<Vec<_>>(),
                        "{at}: to USB"
                    );
                    if both_ways {
                        assert_eq!(
                            packets_of(run_usb(words)),
                            packets,
                            "{at}: decoding the USB packets back"
                        );
                    }
                }
                _ => panic!("{at}: an encoder case expects din or usb"),
            }
        }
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
