# deluge_host_chains

The host's effect chains as the model and the UI name them: the params a chain has — the song master's, a kit's
affect-entire's and an audio track's (`params.h`) — how a chain's param element names and lays them out
(`element_names.h`, `naming.h`, `set_layout.h`), and the remote-controls pages the mod buttons' knobs move on each
(`pages.h`).

Rules:
- Include only `plugin/types/`, the plugin contract's publisher and state handle (`plugin/remote_controls_publisher.h`,
  `plugin/state_handle.h`), the effects' headers its rows and pages name (`effects/plugin.h`, `words.h`,
  `setting_params.h`, `state.h`, `params.h`, `param_row.h`) and the standard library (`scripts/layers.toml`).
- Its effect rows are the effects' params at its own ids.
- A page is built with no allocation.
