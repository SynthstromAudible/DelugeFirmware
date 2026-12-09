//! Any DIN byte stream: no panic, and every packet the decoder gives conforms to UMP.
#![no_main]

use deluge_midi_wire::DinDecoder;
use libfuzzer_sys::fuzz_target;

fuzz_target!(|bytes: &[u8]| {
    let mut decoder = DinDecoder::new();
    for (stamp, &byte) in (0u32..).zip(bytes) {
        if let Some(out) = decoder.push(byte, stamp) {
            assert!(out.ump.is_conforming(), "{:08X?}", out.ump.words);
            assert_eq!(out.stamp, stamp);
        }
    }
});
