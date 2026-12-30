# deluge_project

The project model: the authoritative source of everything saved to disk (`docs/dev/project_model_north_star.md`). Owner
records on versions (`record_store.h`, `capture_stores.h`), the transaction a step's writes are noted into
(`transaction.cppm`, module `deluge.project.transaction`) and the recorder a writer is passed (`recorder.h`,
`unrecorded.h`), the song's documents (`document.h`, `preset_document.h`) and
their codecs, clean (`clean_codec.h`, `clean_header.h`) and layered (`param_codec.h`, `param_encode.h`); durable
addresses (`clip_address.h`, `kit_row_address.h`, `param_address.h`, `baseline_address.h`); params, automation and
baselines (`param_layers.h`, `param_node.h`, `baselines.h`); the arrangement, clip values and arp records; `topology/`
(what each track plays) and `schema/` (the clean documents' schemas).

Rules:
- Include only `plugin/types/`, `note_devices/arp/`, the four `plugin/` headers its row names (`state_handle.h`,
  `plugin.h`, `setting_fields.h`, `sync_codec.h`), `serialization/`, `music/`, `base/panic.h`, `base/numeric/`
  (fixed point, division, limits) and the standard library (`scripts/layers.toml`). Model layer: never `host/`,
  `storage/`, `ui/` or `app/`.
- The engine is a player of the model: it builds runtime snapshots from it and owns nothing persistent.
- What the model needs from its host — memory (`model_memory.h`), excluding the render around a structural edit
  (`edit_guard.h`) — is supplied by the host at link time.
- Integer division goes through `deluge.base.numeric.divide` (the device has no integer divide).
