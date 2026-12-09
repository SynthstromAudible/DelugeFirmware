//! The UMP layout vectors in `tests/fixtures/midi/ump_vectors.txt`, which the C++ `deluge::midi::Ump`
//! (`tests/unit/midi/ump_spec.cpp`) passes too: the two layouts cannot drift apart.

use deluge_midi_wire::{Ump, message_to_ump, ump_to_message};

const VECTORS: &str = include_str!("../../../../tests/fixtures/midi/ump_vectors.txt");

fn hex(field: &str) -> u32 {
    u32::from_str_radix(field, 16).unwrap_or_else(|_| panic!("bad hex field {field:?}"))
}

fn byte(field: &str) -> u8 {
    u8::try_from(hex(field)).unwrap_or_else(|_| panic!("field {field:?} is not a byte"))
}

#[test]
fn every_vector_holds() {
    let mut checked = 0;
    for (number, raw) in VECTORS.lines().enumerate() {
        let line = raw.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        let (input, expected) = line
            .split_once("=>")
            .unwrap_or_else(|| panic!("line {}: no =>", number + 1));
        let input: Vec<&str> = input.split_whitespace().collect();
        let expected: Vec<&str> = expected.split_whitespace().collect();
        match input.as_slice() {
            ["to", kind, channel, data1, data2, group] => {
                let kind = byte(kind);
                let status = if kind >= 0xF0 {
                    kind
                } else {
                    kind | (byte(channel) & 0x0F)
                };
                let got = message_to_ump(status, byte(data1), byte(data2), byte(group))
                    .map(|u| u.words[0]);
                let want = match expected.as_slice() {
                    ["none"] => None,
                    [word] => Some(hex(word)),
                    _ => panic!("line {}: bad expectation", number + 1),
                };
                assert_eq!(got, want, "line {}: {raw}", number + 1);
            }
            ["from", word] => {
                let got = ump_to_message(&Ump {
                    words: [hex(word), 0, 0, 0],
                });
                let want = match expected.as_slice() {
                    ["none"] => None,
                    [status, data1, data2] => Some((byte(status), byte(data1), byte(data2))),
                    _ => panic!("line {}: bad expectation", number + 1),
                };
                assert_eq!(got, want, "line {}: {raw}", number + 1);
            }
            _ => panic!("line {}: unknown vector {raw:?}", number + 1),
        }
        checked += 1;
    }
    assert!(checked >= 60, "only {checked} vectors read");
}
