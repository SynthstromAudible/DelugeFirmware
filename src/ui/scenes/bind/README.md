# deluge_ui_scenes_bind

The scenes' read and write ports: the readers that answer a scene by address (`model_reader.h`, `chain_reader.h`,
`device_reader.h`, `slot_reader.h`), a target's value, range, choices and names and the write for a menu value
(`dispatch.h`, `setting_context.h`, `param_display.h`, `param_facts.h`), what the gold knobs assemble their pages
from (`page_sources.h`, `knob_assignment.h`), and `ports/`: one interface per thing a scene reads or asks for (the
arrangement, automation, the card, clips, auditions, …), which the app implements.

Rules:
- Include only what its `scripts/layers.toml` row names: `project/`, `arp/`, `ui/controls/`, `plugin/`,
  `instruments/classic/`, `effects/`, `host/chains/`, `serialization/`, `midi/device_id.cppm`, `music/`,
  `ui/views/waveform/peaks.h`, `base/panic.h`, `base/containers/`, `ui/scenes/services/setting_names.h`,
  `gui/l10n/strings.h`, and the standard library.
- A port is an interface: the scenes name it, the app's `ports/` implement it (`docs/dev/code_layout_north_star.md`).
- `ui/scenes/services/setting_names.h` is the setting rows' name table, and the one upward edge: bind sits below the
  scenes, yet `dispatch.cpp` asks it for a row's names. It is sanctioned by name in bind's `scripts/layers.toml` row
  (no other `ui/scenes/` path is), because a row's names are what a menu value's choices show and the table keys them
  by the same row paths bind resolves. Bind only declares the call: `setting_names.cpp` is compiled into
  `deluge_ui_scenes`, the library that links bind, and a spec driver that links bind without the scenes lists it in
  its sources. `gui/l10n/strings.h` is legacy's spelling of the text ids, until the migration's last wave.
