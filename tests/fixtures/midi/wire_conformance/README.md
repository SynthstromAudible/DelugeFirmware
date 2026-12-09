# MIDI wire conformance vectors

The permanent tests of `deluge_midi_wire` (`src/midi/wire`): input streams and the packets the MIDI 1.0, USB-MIDI 1.0
and UMP specifications require from them. `src/midi/wire/tests/conformance.rs` runs every `*.txt` file here. A bug
fix adds a vector.

Each case is an input line followed by an expectation line. Fields are hex unless noted, `#` starts a comment, and a
comment names the rule a case pins.

- `din <bytes…>`: DIN bytes into a fresh `DinDecoder`; byte *i* carries stamp *i*.
- `usb <packets…>`: USB-MIDI 1.0 event packets into a fresh `UsbDecoder`, each 8 hex digits of its 4 bytes in wire
  order (`09903C40`); packet *i* carries stamp *i*.
- `ump <packets…>`: packets into `din_encode` and a fresh `UsbEncoder`.
- `=> <packet>@<stamp> …`: the decoders' packets, in order. A packet is its words in hex joined by `.`
  (`30163C00.00000000`); the stamp is decimal. A bare `=>` expects nothing.
- `=> din <bytes…>` and `=> usb <packets…>`: an encoder's output, the stream's outputs concatenated.
