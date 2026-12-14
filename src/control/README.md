# deluge_control

What a received control does. Today: the MIDI dispatcher (`control/midi_dispatch.h`), which decides which of learn,
MPE expression, global commands, the song's section and clip mappings, MIDI follow, the song's knobs and the outputs
hear a received channel-voice message, in what order, and which of them claims it.

Rules:
- Include only `midi/` (the message), `project/` (the target types), `base/function_ref.h` and the standard library
  (`scripts/layers.toml`).
- Pure: no device, group, song or UI state. The firmware hands the dispatcher a `Lookup` (which commands and mappings
  a control hits — `MidiBindings` and `MappingIndex` in `src/deluge/io/midi/received_dispatch.cpp`) and `Receivers`
  (what each part of the app then does). Tests hand it a table and a recorder (`tests/unit/control/`).
- Runs on the MIDI receive path: no allocation, no exceptions.
- Routing rules live here and only here; matching (which control hits which target) stays with the lookup.
