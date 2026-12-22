# deluge_ui_controls

What the controls do, pure: the board's map from physical to logical controls (`ui/controls/board.h`); the gold knobs'
focus, pages and arithmetic (`ui/controls/knob_focus.h`, `ui/controls/page.h`, `ui/controls/pages.h`,
`ui/controls/knob_math.h`); what a knob's turn or press and a mod button's press resolve to (`ui/controls/resolve.h`,
`ui/controls/section.h`); MIDI follow, learned knobs and takeover (`ui/controls/follow.h`, `ui/controls/learned.h`,
`ui/controls/takeover.h`); and where a control's writes go (`ui/controls/sink.h`) and what it reads beyond the model
(`ui/controls/facts.h`).

Rules:
- Include only `project/`, `plugin/`, `serialization/`, `base/panic.h` and the standard library (`scripts/layers.toml`).
- Pure: the scenes, a MIDI follow and a spec read the same answer. A control's writes are requests in
  `ui/controls/sink.h` that a host applies as Edits or runtime commands; the controls name no Edit and no engine object.
