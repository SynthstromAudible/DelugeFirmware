//! Tests the MIDI read loops behind `deluge_midi_read_ump`: DIN bytes and USB-MIDI packets go through the wire
//! decoders into stamped UMP, within the read's room, and nothing taken from a source is lost.
//!
//! A `VecDeque` of stamped items stands in for the UART buffer and the USB class's packet queue.

use std::collections::VecDeque;

use deluge_midi_wire::{DinDecoder, Stamped, UsbDecoder};
use deluge_platform_device::peripherals::midi_read::{
    DIN_BYTES_PER_READ, ReaderState, read_din, read_usb,
};

fn din(decoder: &mut DinDecoder, room: usize, source: &mut VecDeque<(u8, u32)>) -> Vec<Stamped> {
    let mut out = Vec::new();
    let n = read_din(decoder, room, || source.pop_front(), |s| out.push(s));
    assert_eq!(n, out.len());
    out
}

fn usb(
    decoder: &mut UsbDecoder,
    room: usize,
    source: &mut VecDeque<([u8; 4], u32)>,
) -> Vec<Stamped> {
    let mut out = Vec::new();
    let n = read_usb(decoder, room, || source.pop_front(), |s| out.push(s));
    assert_eq!(n, out.len());
    out
}

fn words(out: &[Stamped]) -> Vec<u32> {
    out.iter().map(|s| s.ump.words[0]).collect()
}

fn note_on(key: u8) -> [u8; 4] {
    [0x09, 0x90, key, 0x40]
}

#[test]
fn din_note_carries_completing_stamp() {
    let mut source = VecDeque::from([(0x90, 1), (0x3C, 2), (0x40, 3)]);
    let out = din(&mut DinDecoder::new(), 64, &mut source);
    assert_eq!(words(&out), [0x2090_3C40]);
    assert_eq!(out[0].stamp, 3);
}

#[test]
fn din_reads_twelve_then_the_rest() {
    assert_eq!(DIN_BYTES_PER_READ, 12);
    let mut source: VecDeque<(u8, u32)> = (0..5u8)
        .flat_map(|k| [0x90, 0x3C + k, 0x40])
        .map(|b| (b, 0))
        .collect();
    let mut decoder = DinDecoder::new();
    let first = din(&mut decoder, 64, &mut source);
    assert_eq!(
        words(&first),
        [0x2090_3C40, 0x2090_3D40, 0x2090_3E40, 0x2090_3F40]
    );
    assert_eq!(source.len(), 3);
    let second = din(&mut decoder, 64, &mut source);
    assert_eq!(words(&second), [0x2090_4040]);
    assert!(source.is_empty());
}

#[test]
fn din_stops_when_full() {
    let mut source: VecDeque<(u8, u32)> = [0x90, 0x3C, 0x40, 0x90, 0x3C, 0x41]
        .into_iter()
        .map(|b| (b, 0))
        .collect();
    let mut decoder = DinDecoder::new();
    assert_eq!(words(&din(&mut decoder, 1, &mut source)), [0x2090_3C40]);
    assert_eq!(words(&din(&mut decoder, 1, &mut source)), [0x2090_3C41]);
}

#[test]
fn usb_drains_every_transfer() {
    let mut source: VecDeque<([u8; 4], u32)> =
        (0..40u8).map(|k| (note_on(k), u32::from(k / 16))).collect();
    let out = usb(&mut UsbDecoder::new(), 64, &mut source);
    assert_eq!(out.len(), 40);
    assert!(source.is_empty());
    for (k, s) in out.iter().enumerate() {
        assert_eq!(s.ump.words[0], 0x2090_0040 | ((k as u32) << 8));
        assert_eq!(s.stamp, k as u32 / 16);
    }
}

#[test]
fn usb_packet_waits_for_room() {
    let mut source = VecDeque::from([(note_on(0x3C), 0), (note_on(0x3D), 0)]);
    assert!(usb(&mut UsbDecoder::new(), 1, &mut source).is_empty());
    assert_eq!(source.len(), 2);
}

#[test]
fn usb_stops_at_room() {
    let mut source: VecDeque<([u8; 4], u32)> = (0..100u8).map(|k| (note_on(k), 0)).collect();
    let mut decoder = UsbDecoder::new();
    assert_eq!(usb(&mut decoder, 64, &mut source).len(), 63);
    assert_eq!(usb(&mut decoder, 64, &mut source).len(), 37);
    assert!(source.is_empty());
}

#[test]
fn reader_state_refuses_an_overlapping_reader() {
    let state = ReaderState::new(0u32);
    let inner = state.with(|n| {
        *n += 1;
        state.with(|n| *n += 1)
    });
    assert_eq!(inner, Some(None));
    assert_eq!(state.with(|n| *n), Some(1));
}

#[test]
fn reader_state_frees_after_a_panicking_reader() {
    let state = ReaderState::new(0u32);
    let unwound = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        state.with(|_| panic!("a reader that panics"));
    }));
    assert!(unwound.is_err());
    assert_eq!(state.with(|n| *n), Some(0));
}
