//! Any stream of USB-MIDI 1.0 event packets: no panic, and every packet the decoder gives conforms to UMP and keeps
//! its cable as its group.
#![no_main]

use deluge_midi_wire::UsbDecoder;
use libfuzzer_sys::fuzz_target;

fuzz_target!(|bytes: &[u8]| {
    let mut decoder = UsbDecoder::new();
    for (stamp, packet) in (0u32..).zip(bytes.chunks_exact(4)) {
        let packet = [packet[0], packet[1], packet[2], packet[3]];
        for out in decoder.push(packet, stamp) {
            assert!(out.ump.is_conforming(), "{:08X?}", out.ump.words);
            assert_eq!(out.ump.group(), packet[0] >> 4);
            assert_eq!(out.stamp, stamp);
        }
    }
});
