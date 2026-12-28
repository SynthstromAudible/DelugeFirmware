# deluge_plugin_types

The vocabulary the host↔plugin contract shares with everything that names a param or a setting: param ids and kinds
(`param.h`, `param_kind.h`), how a stored word maps to a knob position and a menu number (`param_mapping.h`,
`display_mapping.h`, `setting_units.h`), how a file names a param (`param_naming.h`, `set_layout.h`), settings
(`setting.h`, `arp.h`, `arp_rhythm.h`), sync flavours (`sync.h`), remote-controls pages (`remote_controls.h`), a
plugin's stable id (`plugin_id.h`), and the words a host and its plugins share about voices and playback
(`voice_priority.h`, `cull_kind.h`, `interpolation_mode.h`, `mod_space.h`, `rate_tables.h`), and the engine-view record every engine reports its sound's state through for the screen to draw
(`engine_view.h`), with the names of the drawings an engine shows (`engine_drawing.h`). A param a plugin publishes
(`float_param.h`), what it leases from its host (`resource.h`), what its activation fixes (`activate.h`) and every
effect's dry/wet param id (`param.h`) are here too, so code that only renders can name them without the plugin contract.

Rules:
- Include only `base/numeric/` (fixed point: a menu number is a Q31 word times its steps) and the standard library
  (`scripts/layers.toml`).
- Header-only vocabulary: values and pure functions, no state.
- A param's id is stable: a plugin never reuses one, and a new param takes a new one.
- A host converts a param's word only through `param_mapping.h`'s functions, and never switches on a param.
