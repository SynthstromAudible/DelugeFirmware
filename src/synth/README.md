# deluge_synth_*

The contracts every instrument's code implements, three modules (`<name>.cppm`, partitions in `<name>/`):

- `deluge.synth.source` (`source.cppm`): the L1 source contract, `BasicSource<B>`: one voice's worth of one sound
  source rendered into a block from the block's modulated controls.
- `deluge.synth.engine` (`engine.cppm`): the engine contract, `BasicEngine<B>`: the coordinator that plays a voice's
  unison parts through its sources and mixes them.
- `deluge.synth.voice` (`voice.cppm`, `voice/`): what an instrument's voices and their host exchange: the voice clock
  the cull order reads (`:clock`), the host's seams the voice pool runs over (`:host`) and the engine's facts for one
  block (`:block`).

The contracts are templates over a numeric backend (`B`), which supplies every sample, control, note and block type.
The backends are the instruments': classic's `Fixed` is in `instruments/classic/audio/backend`, modern's float one in
`instruments/modern/audio`.

Rules:
- `synth` names no backend, no instrument and nothing of the app: it includes only `dsp/`, `base/`, `plugin/types/`
  and the standard library (`scripts/layers.toml`, library `synth`; `synth-contracts-clean` holds the same over
  everything the contracts reach).
- Only instruments use `synth`, and no instrument uses another: a piece both instruments need moves down into `synth`
  or `dsp` (`docs/dev/code_layout_north_star.md`).
