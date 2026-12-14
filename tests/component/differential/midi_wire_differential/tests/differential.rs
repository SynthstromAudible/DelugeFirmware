//! deluge-sdk's MIDI wire codecs (`deluge_midi::wire`) against the frozen legacy oracle: the same seeded streams through both, compared message for
//! message, SysEx for SysEx, stamp for stamp and cable for cable. The oracle runs with every listed fix switched on;
//! each fix must change the legacy outcome somewhere in the run, and the run must differ with any one switched off.
//!
//! A migration gate (the registry's midi-wire-differential, explained in the root Cargo.toml): retired, with the
//! oracle, once MIDI library phase 3 has shipped in a release. The SDK's conformance vectors
//! (deluge-sdk `crates/deluge-midi/tests/fixtures/wire_conformance`) are the permanent tests.

use deluge_midi::wire::{
    DinDecoder, DinEncoder, Stamped, Sysex7Status, Ump, UsbDecoder, UsbEncoder, message_to_ump,
    sysex7, sysex7_bytes, ump_to_message,
};
use midi_wire_differential::{
    ALL_FIXES, Event, FIXES, Oracle, din_send, pack_event, sysex_usb_pack,
};

const SEEDS: u32 = 150;
/// The first stamp, so every run crosses the wrap.
const FIRST_STAMP: u32 = u32::MAX - 150;

/// The fixes each receive path can show.
const DIN_FIXES: [u32; 3] = [1, 3, 5];
const USB_FIXES: [u32; 10] = [0, 1, 2, 4, 5, 6, 7, 8, 9, 10];

/// A small xorshift generator: the tests need no dependency.
struct Rng(u32);

impl Rng {
    fn new(seed: u32) -> Self {
        Self(seed.wrapping_mul(2_654_435_761) | 1)
    }

    fn next(&mut self) -> u32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        self.0
    }

    fn below(&mut self, n: u32) -> u32 {
        self.next() % n
    }

    fn byte(&mut self) -> u8 {
        self.next() as u8
    }

    fn data(&mut self) -> u8 {
        self.byte() & 0x7F
    }

    fn pick<T: Copy>(&mut self, items: &[T]) -> T {
        items[self.below(items.len() as u32) as usize]
    }
}

const REAL_TIME: [u8; 8] = [0xF8, 0xFA, 0xFB, 0xFC, 0xFE, 0xFF, 0xF9, 0xFD];

fn voice_status(rng: &mut Rng) -> u8 {
    0x80 + rng.below(0x70) as u8
}

fn bytes_per_status(status: u8) -> usize {
    deluge_midi::wire::bytes_per_status(status)
}

/// A DIN stream weighted toward what the fixes touch: running status, real-time inside messages and SysEx, SysEx
/// interrupted or followed by data, stray F7, undefined bytes.
fn din_stream(rng: &mut Rng) -> Vec<u8> {
    let mut out = Vec::new();
    while out.len() < 2500 {
        match rng.below(100) {
            0..=24 => {
                let status = voice_status(rng);
                out.push(status);
                for _ in 1..bytes_per_status(status) {
                    out.push(rng.data());
                }
            }
            25..=39 => {
                for _ in 0..=rng.below(2) {
                    out.push(rng.data());
                }
            }
            40..=49 => out.push(rng.pick(&REAL_TIME)),
            50..=61 => {
                out.push(0xF0);
                for _ in 0..rng.below(30) {
                    out.push(if rng.below(10) == 0 {
                        rng.pick(&REAL_TIME)
                    } else {
                        rng.data()
                    });
                }
                match rng.below(10) {
                    0 => out.push(voice_status(rng)),
                    1 => {}
                    _ => out.push(0xF7),
                }
            }
            62..=71 => {
                out.push(rng.pick(&[0xF1, 0xF2, 0xF3, 0xF6]));
                for _ in 0..rng.below(3) {
                    out.push(rng.data());
                }
            }
            72..=75 => out.push(rng.pick(&[0xF4, 0xF5])),
            76..=79 => out.push(0xF7),
            80..=89 => out.push(rng.byte()),
            _ => {
                out.extend([voice_status(rng), rng.data(), 0xF0, rng.data(), 0xF7]);
                out.extend([rng.data(), rng.data()]);
            }
        }
    }
    out
}

/// A USB packet `[header, status, data1, data2]`.
fn packet(cable: u8, cin: u8, status: u8, data1: u8, data2: u8) -> [u8; 4] {
    [(cable << 4) | cin, status, data1, data2]
}

/// USB transfers of 1–16 packets on cables 0–3, SysEx interleaved across cables and sometimes malformed.
fn usb_stream(rng: &mut Rng) -> Vec<Vec<[u8; 4]>> {
    let mut queues: Vec<Vec<[u8; 4]>> = vec![Vec::new(); 4];
    let mut transfers = Vec::new();
    for _ in 0..300 {
        let mut transfer = Vec::new();
        for _ in 0..=rng.below(16) {
            let cable = rng.below(4) as u8;
            if !queues[usize::from(cable)].is_empty() && rng.below(2) == 0 {
                transfer.push(queues[usize::from(cable)].remove(0));
                continue;
            }
            let p = match rng.below(100) {
                0..=24 => {
                    let cin = 0x8 + rng.below(7) as u8;
                    let status = if rng.below(5) == 0 {
                        rng.byte()
                    } else {
                        (cin << 4) | rng.below(16) as u8
                    };
                    let (mut d1, mut d2) = (rng.data(), rng.data());
                    match rng.below(16) {
                        0 => d1 |= 0x80,
                        1 => d2 |= 0x80,
                        _ => {}
                    }
                    packet(cable, cin, status, d1, d2)
                }
                25..=31 => {
                    let cin = rng.pick(&[0x2u8, 0x3]);
                    let status = match (rng.below(10), cin) {
                        (0..=2, _) => rng.byte(),
                        (_, 0x2) => rng.pick(&[0xF1, 0xF3]),
                        _ => 0xF2,
                    };
                    packet(cable, cin, status, rng.data(), rng.data())
                }
                32..=39 => {
                    let status = rng.pick(&[
                        0xF6, 0xF8, 0xFA, 0xFB, 0xFC, 0xFE, 0xFF, 0xF9, 0xFD, 0xF1, 0xF3, 0x93,
                    ]);
                    packet(cable, 0xF, status, 0, 0)
                }
                40..=47 => {
                    let status = rng.pick(&[0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xF1, 0xF0, 0x40]);
                    packet(cable, 0x5, status, 0, 0)
                }
                48..=69 => {
                    let mut message = vec![0xF0];
                    message.extend((0..rng.below(20)).map(|_| rng.data()));
                    message.push(0xF7);
                    match rng.below(20) {
                        0 | 1 => {
                            let at = 1 + rng.below(message.len() as u32 - 1) as usize;
                            message[at] = 0x80 | rng.byte();
                        }
                        2 => *message.last_mut().unwrap() = rng.byte(),
                        3 => message.insert(1 + rng.below(message.len() as u32 - 1) as usize, 0xF0),
                        _ => {}
                    }
                    let packed = sysex_usb_pack(&message, cable);
                    queues[usize::from(cable)].extend(packed.iter().map(|w| w.to_be_bytes()));
                    continue;
                }
                70..=74 => packet(
                    cable,
                    rng.below(2) as u8,
                    rng.byte(),
                    rng.byte(),
                    rng.byte(),
                ),
                75..=79 => {
                    let [a, b, c, d] = rng.next().to_be_bytes();
                    [(a & 0x3F), b, c, d]
                }
                80..=84 => packet(
                    cable,
                    rng.pick(&[0x4u8, 0x6, 0x7]),
                    rng.data(),
                    rng.data(),
                    0xF7,
                ),
                _ => match rng.below(3) {
                    0 => packet(
                        cable,
                        0xC,
                        0xC0 | rng.below(16) as u8,
                        rng.data(),
                        0x80 | rng.byte(),
                    ),
                    1 => packet(cable, 0xF, 0xF8, 0xFF, 0xFF),
                    _ => packet(cable, 0x2, 0xF3, rng.data(), 0x80 | rng.byte()),
                },
            };
            transfer.push(p);
        }
        transfers.push(transfer);
    }
    transfers
}

/// The new side's packets as the legacy side's events: SysEx chunks reassembled per group, an unclosed SysEx
/// discarded when the next Start or Complete arrives on its group (the rule phase 3's L2 reassembler follows).
fn reassemble(packets: impl IntoIterator<Item = Stamped>) -> Vec<Event> {
    let mut open: [Option<Vec<u8>>; 16] = Default::default();
    let mut events = Vec::new();
    for Stamped { stamp, ump } in packets {
        let cable = ump.group();
        if let Some((status, bytes)) = sysex7_bytes(&ump) {
            let slot = &mut open[usize::from(cable)];
            if matches!(status, Sysex7Status::Start | Sysex7Status::Complete) {
                *slot = Some(vec![0xF0]);
            }
            if let Some(message) = slot {
                message.extend(bytes.as_slice());
            }
            if matches!(status, Sysex7Status::End | Sysex7Status::Complete)
                && let Some(mut message) = slot.take()
            {
                message.push(0xF7);
                events.push(Event::Sysex {
                    cable,
                    bytes: message,
                    stamp,
                });
            }
            continue;
        }
        let (status, data1, data2) =
            ump_to_message(&ump).expect("the decoders emit only MIDI 1.0 content");
        events.push(Event::Message {
            cable,
            status,
            data1,
            data2,
            stamp,
        });
    }
    events
}

fn stamps(len: usize) -> Vec<u32> {
    (0..len as u32)
        .map(|i| FIRST_STAMP.wrapping_add(i))
        .collect()
}

fn new_din(bytes: &[u8]) -> Vec<Event> {
    let mut decoder = DinDecoder::new();
    reassemble(
        bytes
            .iter()
            .zip(stamps(bytes.len()))
            .filter_map(|(&b, s)| decoder.push(b, s)),
    )
}

fn new_usb(transfers: &[Vec<[u8; 4]>]) -> Vec<Event> {
    let mut decoder = UsbDecoder::new();
    let mut packets = Vec::new();
    for (transfer, stamp) in transfers.iter().zip(stamps(transfers.len())) {
        for &p in transfer {
            packets.extend(decoder.push(p, stamp));
        }
    }
    reassemble(packets)
}

fn legacy_usb(oracle: &mut Oracle, transfers: &[Vec<[u8; 4]>]) -> Vec<Event> {
    transfers
        .iter()
        .zip(stamps(transfers.len()))
        .flat_map(|(t, stamp)| oracle.usb_transfer(t, stamp))
        .collect()
}

/// Where two event streams first differ, with what each holds there.
fn first_difference(legacy: &[Event], new: &[Event]) -> Option<String> {
    let at = legacy
        .iter()
        .zip(new)
        .position(|(a, b)| a != b)
        .unwrap_or(legacy.len().min(new.len()));
    (legacy.len() != new.len() || at < legacy.len()).then(|| {
        format!(
            "event {at}: legacy {:?}, new {:?} (legacy {} events, new {})",
            legacy.get(at),
            new.get(at),
            legacy.len(),
            new.len()
        )
    })
}

/// Every run's stamps pass `u32::MAX` and wrap to 0.
fn assert_crosses_the_wrap(len: usize) {
    assert!(
        len as u64 > u64::from(u32::MAX - FIRST_STAMP) + 1,
        "{len} inputs from {FIRST_STAMP} never wrap"
    );
}

fn fix_name(fix: u32) -> &'static str {
    FIXES[fix as usize].1
}

/// Runs every seed with `fixes` on; returns the first difference and how often each fix fired.
fn run(fixes: u32, din: bool) -> (Option<String>, Vec<u32>) {
    let mut fired = vec![0; FIXES.len()];
    for seed in 0..SEEDS {
        let mut rng = Rng::new(seed + if din { 0 } else { 10_000 });
        let mut oracle = Oracle::new(fixes);
        let (legacy, new) = if din {
            let bytes = din_stream(&mut rng);
            assert_crosses_the_wrap(bytes.len());
            (oracle.din(&bytes, &stamps(bytes.len())), new_din(&bytes))
        } else {
            let transfers = usb_stream(&mut rng);
            assert_crosses_the_wrap(transfers.len());
            (legacy_usb(&mut oracle, &transfers), new_usb(&transfers))
        };
        for (fix, count) in fired.iter_mut().enumerate() {
            *count += oracle.fix_count(fix as u32);
        }
        if let Some(difference) = first_difference(&legacy, &new) {
            return (Some(format!("seed {seed}: {difference}")), fired);
        }
    }
    (None, fired)
}

fn matches_legacy(din: bool, fixes: &[u32]) {
    let (difference, fired) = run(ALL_FIXES, din);
    assert_eq!(
        difference, None,
        "the new decoder differs from the legacy oracle with every listed fix on"
    );
    for &fix in fixes {
        assert!(
            fired[fix as usize] > 0,
            "the run never exercised {}",
            fix_name(fix)
        );
    }
}

#[test]
fn din_matches_legacy() {
    matches_legacy(true, &DIN_FIXES);
}

#[test]
fn usb_matches_legacy() {
    matches_legacy(false, &USB_FIXES);
}

/// Each fix is needed: switch it off and the legacy oracle differs from the new decoder somewhere.
#[test]
fn every_fix_is_needed() {
    for (fix, name) in FIXES {
        let without = ALL_FIXES & !(1 << fix);
        let din = DIN_FIXES.contains(&fix) && run(without, true).0.is_some();
        let usb = USB_FIXES.contains(&fix) && run(without, false).0.is_some();
        assert!(
            din || usb,
            "switching off {name} changes nothing: the fix is not what the new decoder does"
        );
    }
}

#[test]
fn din_encoder_matches_send_serial_midi() {
    let mut rng = Rng::new(7);
    for status in 0x80..=0xFFu8 {
        for _ in 0..8 {
            let (data1, data2) = (rng.data(), rng.data());
            let Some(ump) = message_to_ump(status, data1, data2, 0) else {
                continue;
            };
            assert_eq!(
                DinEncoder::new().push(&ump).as_slice(),
                din_send(status, data1, data2),
                "status {status:02X}"
            );
        }
    }
}

/// A SysEx body as the decoders chunk it.
fn chunks(cable: u8, body: &[u8]) -> Vec<Ump> {
    if body.len() <= 6 {
        return vec![sysex7(cable, Sysex7Status::Complete, body)];
    }
    let parts: Vec<&[u8]> = body.chunks(6).collect();
    let last = parts.len() - 1;
    let status = |i| match i {
        0 => Sysex7Status::Start,
        _ if i == last => Sysex7Status::End,
        _ => Sysex7Status::Continue,
    };
    parts
        .iter()
        .enumerate()
        .map(|(i, part)| sysex7(cable, status(i), part))
        .collect()
}

#[test]
fn usb_sysex_matches_send_sysex() {
    let mut rng = Rng::new(11);
    for len in 0..=40 {
        for cable in 0..4 {
            let body: Vec<u8> = (0..len).map(|_| rng.data()).collect();
            let mut encoder = UsbEncoder::new();
            let ours: Vec<u32> = chunks(cable, &body)
                .iter()
                .flat_map(|u| encoder.push(u))
                .map(u32::from_be_bytes)
                .collect();
            let message: Vec<u8> = [0xF0].into_iter().chain(body).chain([0xF7]).collect();
            assert_eq!(
                ours,
                sysex_usb_pack(&message, cable),
                "a {len}-byte SysEx on cable {cable}"
            );
        }
    }
}

#[test]
fn usb_messages_match_pack_event() {
    let mut rng = Rng::new(13);
    for status in 0x80..=0xFFu8 {
        for cable in [0u8, 3, 15] {
            let (data1, data2) = (rng.data(), rng.data());
            let Some(ump) = message_to_ump(status, data1, data2, cable) else {
                continue;
            };
            let (_, used1, used2) = ump_to_message(&ump).unwrap();
            let ours = u32::from_be_bytes(UsbEncoder::new().push(&ump).as_slice()[0]);
            let legacy = pack_event(status, used1, used2, cable);
            if matches!(status, 0xF1 | 0xF3) {
                // The one divergence: USB-MIDI 1.0 puts F1 and F3 on code index 0x2, pack_event on 0xF
                assert_eq!(
                    ours,
                    (legacy & !0x0F00_0000) | 0x0200_0000,
                    "status {status:02X}"
                );
            } else {
                assert_eq!(ours, legacy, "status {status:02X} on cable {cable}");
            }
        }
    }
}

/// The oracle is frozen: it compiles against no live header that phase 3 could change under it.
#[test]
fn oracle_includes_no_live_header() {
    let oracle = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("oracle");
    for entry in std::fs::read_dir(&oracle).expect("the oracle directory") {
        let path = entry.expect("an oracle file").path();
        let text = std::fs::read_to_string(&path).expect("a readable oracle file");
        for line in text.lines().filter(|l| l.starts_with("#include \"")) {
            let header = line.trim_start_matches("#include \"").trim_end_matches('"');
            assert!(
                oracle.join(header).is_file(),
                "{} includes {header}, outside the oracle",
                path.display()
            );
        }
    }
}
