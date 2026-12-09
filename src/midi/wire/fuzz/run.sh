#!/bin/sh
# Gate midi-wire-fuzz:
#     Fuzzes deluge_midi_wire for 60 s per target: din_decode and usb_decode (no input panics or gives a packet that
#     doesn't conform to UMP) and round_trip (decode, encode and decode again keeps every message and whole SysEx, on
#     DIN and USB). Needs cargo-fuzz and a nightly toolchain; a crash leaves its input under artifacts/, which becomes
#     a conformance vector before it is fixed.
set -eu
cd "$(dirname "$0")"
for target in din_decode usb_decode round_trip; do
	cargo +nightly fuzz run "$target" -- -max_total_time="${MIDI_WIRE_FUZZ_SECONDS:-60}"
done
