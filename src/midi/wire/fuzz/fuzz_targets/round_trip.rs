//! Decode, encode and decode again keeps every message and every whole SysEx, on DIN and on USB.
//!
//! The comparison is of what a receiver acts on: messages, and SysEx reassembled whole (an unclosed SysEx is
//! discarded at its group's next Start or Complete). The packets themselves may differ: a SysEx cut short leaves
//! chunks that its re-encoding no longer completes.
#![no_main]

use deluge_midi_wire::{
    DinDecoder, DinEncoder, Stamped, Sysex7Status, Ump, UsbDecoder, UsbEncoder, sysex7_bytes,
    ump_to_message,
};
use libfuzzer_sys::fuzz_target;

#[derive(PartialEq, Eq, Debug)]
enum Event {
    Message(u8, (u8, u8, u8)),
    Sysex(u8, Vec<u8>),
}

/// Each group's messages, and each group's whole SysEx, in order.
fn events(packets: impl IntoIterator<Item = Ump>) -> [(Vec<Event>, Vec<Event>); 16] {
    let mut open: [Option<Vec<u8>>; 16] = Default::default();
    let mut out: [(Vec<Event>, Vec<Event>); 16] = Default::default();
    for ump in packets {
        let group = ump.group();
        let (messages, sysex) = &mut out[usize::from(group)];
        if let Some((status, bytes)) = sysex7_bytes(&ump) {
            let slot = &mut open[usize::from(group)];
            if matches!(status, Sysex7Status::Start | Sysex7Status::Complete) {
                *slot = Some(Vec::new());
            }
            if let Some(message) = slot {
                message.extend(bytes.as_slice());
            }
            if matches!(status, Sysex7Status::End | Sysex7Status::Complete)
                && let Some(message) = slot.take()
            {
                sysex.push(Event::Sysex(group, message));
            }
        } else {
            messages.push(Event::Message(
                group,
                ump_to_message(&ump).expect("MIDI 1.0 content"),
            ));
        }
    }
    out
}

fn umps(stamped: impl IntoIterator<Item = Stamped>) -> Vec<Ump> {
    stamped.into_iter().map(|s| s.ump).collect()
}

fuzz_target!(|bytes: &[u8]| {
    let mut din = DinDecoder::new();
    let first = umps(bytes.iter().filter_map(|&b| din.push(b, 0)));
    let (mut encoder, mut din) = (DinEncoder::new(), DinDecoder::new());
    let second = umps(
        first
            .iter()
            .flat_map(|u| encoder.push(u))
            .filter_map(|b| din.push(b, 0)),
    );
    assert_eq!(events(second), events(first.iter().copied()), "DIN");

    let mut usb = UsbDecoder::new();
    let first = umps(
        bytes
            .chunks_exact(4)
            .flat_map(|p| usb.push([p[0], p[1], p[2], p[3]], 0)),
    );
    let (mut encoder, mut usb) = (UsbEncoder::new(), UsbDecoder::new());
    let second = umps(
        first
            .iter()
            .flat_map(|u| encoder.push(u))
            .flat_map(|p| usb.push(p, 0)),
    );
    assert_eq!(events(second), events(first.iter().copied()), "USB");
});
