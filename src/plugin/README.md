# deluge_plugin

The host↔plugin contract, shaped as CLAP: the instrument concept (`instrument.h`) and its sibling the effect concept
(`effect.h`), statically dispatched inside a plugin; the events a host sends and receives in a block (`events.h`);
where a plugin plugs in (`plugin.h`); a plugin's state held without its type (`state_handle.h`); settings and the
schema fields made from setting rows (`settings.h`, `setting_fields.h`, `sync_codec.h`); remote-controls publishing
(`remote_controls_publisher.h`); and a host's leases as an interface (`resource_service.h`). `clap/` turns an
instrument or an effect into a `clap_plugin_t`; `types/` is the shared vocabulary (its own library and README);
`resources/` is the desktop hosts' resource provider (its own library).

Rules:
- Include only `serialization/`, `base/panic.h`, `base/numeric/` (an integer type's limits), the vendored CLAP
  headers and the standard library (`scripts/layers.toml`).
- Tiers: activate, deactivate and set_state run on the interaction tier and may allocate through the host;
  start_processing, stop_processing and process run on the audio tier and never allocate.
- The host sees a plugin through this contract and the plugin's public headers only, never `synth/`, `dsp/` or a
  plugin's `detail/` (`docs/dev/code_layout_north_star.md`).
