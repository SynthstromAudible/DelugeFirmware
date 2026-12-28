# deluge_host_midi

The host's MIDI runtime. Today it holds the dispatcher, the module `deluge.host.midi.control` (`control.cppm`, its
implementation unit `control.cpp`): which of learn, MPE expression, global commands, the song's section and clip
mappings, MIDI follow, the song's knobs and the outputs hear a received channel-voice message, in what order, and
which of them claims it. MIDI follow, learn and routing join it here as sibling modules when they leave the legacy
tree.

Rules:
- Import or include only `midi/` (the message), `project/` (the target types), `base/function_ref.h` and the standard
  library (`scripts/layers.toml`).
- Pure: no device, group, song or UI state. The firmware hands the dispatcher a `Lookup` (which commands and mappings
  a control hits: `MidiBindings` and `MappingIndex` in `src/deluge/io/midi/`) and `Receivers`
  (what each part of the app then does). Tests hand it a table and a recorder (`tests/unit/host/midi/`).
- Runs on the MIDI receive path: no allocation, no exceptions.
- Routing rules live here and only here; matching (which control hits which target) stays with the lookup.
