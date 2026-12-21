# deluge_ui_scenes_bind

The scenes' read and write ports: the readers that answer a scene by address (`model_reader.h`, `chain_reader.h`,
`device_reader.h`, `slot_reader.h`), a target's value, range, choices and names and the write for a menu value
(`dispatch.h`, `setting_context.h`, `param_display.h`, `param_facts.h`), what the gold knobs assemble their pages
from (`page_sources.h`, `knob_assignment.h`), and `ports/`: one interface per thing a scene reads or asks for (the
arrangement, automation, the card, clips, auditions, …), which the app implements.

Rules:
- Include only what its `scripts/layers.toml` row names: `project/`, `arp/`, `ui/controls/`, `plugin/`,
  `instruments/classic/`, `effects/`, `host/chains/`, `serialization/`, `midi/device_id.cppm`, `music/`,
  `ui/views/waveform/peaks.h`, `base/panic.h`, `base/fixed_vector.h`, `gui/l10n/setting_names.h`,
  `gui/l10n/strings.h`, and the standard library.
- A port is an interface: the scenes name it, the app's `ports/` implement it (`docs/dev/code_layout_north_star.md`).
- The two `gui/l10n/` headers are legacy's string tables, until they move to `ui/l10n/`.
