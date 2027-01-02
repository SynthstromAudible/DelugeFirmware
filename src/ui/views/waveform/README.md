# deluge_ui_views_waveform

A pure view model of a waveform that no timeline drives: scroll and zoom over a sample's markers, its slicer and its
preview (`ui/views/waveform/view.cppm`), and what each column shows: its peak, or why it has none, and the bars a renderer
draws from a peak (`ui/views/waveform/peaks.cppm`). Each is its own module, imported as
`deluge.ui.views.waveform.view` and `deluge.ui.views.waveform.peaks`.

Rules:
- Import only `deluge.base.numeric.*` and the standard library (`scripts/layers.toml`): no drawing, no sample, no
  card.
- Integer division goes through `deluge.base.numeric.divide` (the device has no integer divide).
