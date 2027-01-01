# deluge_ui_views_grid

Whole pad pictures: each view draws one surface of a scene, or one part of it, from a plain struct describing what it
shows. A view is a pure function of its struct and the frame: it reads no port, model, global or clock and formats no
word. The scene fills the struct (its `present_*` members) and calls the view from `render_grid`.

| target | holds | links |
|---|---|---|
| `deluge_ui_views_grid` (namespace `deluge::ui::views::grid`) | the grid views, one header per picture | `deluge_ui_widgets_grid` |

A `STATIC` library built as C++26; each header is its own module, imported as `deluge.ui.views.grid.<header>`. Its rules are `src/ui/views/oled/README.md`'s (finished words, retained widget state
as a trailing reference, the frame's clock and gates as frame input, no heap, templates or runtime division), with
these differences.

## Rules

- **A view may return `widgets::core::Response`** (or a struct of them): drawing is hit-testing, and on the grid pads
  are input. The same struct and the same frame input give the same pixels and the same `Response`. An OLED view
  that takes no input returns `void`.
- **Input, split by what it changes (both view libraries).** Input that changes only UI state (a list's cursor, the
  focused column, a select press, held select, pads) is claimed by the view through the widgets it calls and returned
  as their `widgets::core::Response` (or a struct of them); the view never acts on one, and the scene alone decides
  what it means. Input that changes a model value (a turn that edits a parameter) is read and claimed by the scene's
  `render_*` and applied to the staged value before the present call, in the same frame; the present step formats the
  new value and the view only draws it. A view takes no other input.
- **Retained widget state** (a keyboard's held keys, `WaveformState`, a tick-flash latch, a zoom's slide) is a reference parameter
  after the struct, so a trailing reference marks exactly the state a view may update.
- **Includes:** only `ui/views/grid/`, `ui/widgets/grid/`, `ui/widgets/core/`, `ui/gfx/grid/` and the standard library
  (`scripts/layers.toml`, rule `ui-views-grid-includes-outside`).
- Names say what the view draws and never reuse an OLED-first view's name.

## The views

| header | views | parity |
|---|---|---|
| `blink` | `blink` (`BlinkPads`: a shortcut blink's plan, counter step and whether the step plays) | the audio recorder, the file browser |
| `waveform` | `waveform` (a sample's peaks as full-height bars over the main pads, monochrome or coloured) | the marker editor, the file browser, the slicer, the audio clip view |
| `playhead` | `playhead` (`Playhead`: each row's tick square, painted, flashed, or both; the flash latch is the trailing `last`) | the marker editor, the slicer, the audio clip view |
| `marker` | `marker_overlay` (`MarkerOverlay`: each column's markers, their colours, the blink's suppression and flood) | the marker editor |
| `slicer` | `slice_marks` (`SliceMarks`: the manual mode's squashed waveform, each slice's mark, and the 64 slots) | the slicer |
| `keyboard` | `keyboard` (`KeyboardPads`: the text keyboard's layout and home row, optionally painted dark; the keyboard's state is the trailing `kb`) | the rename editor, the file browser |
| `row_composite` | `RowComposite` (a clip's note rows laid into one pad row, later rows over earlier ones where they have a note, the undefined columns greyed, with each column's occupancy) | the session's rows, the instrument clip scene's off-screen rows |
| `pad_image` | `pads` (`PadImage`: the 16x8 main pads as a scene kept them, painted back) | the file browser, the audio clip view's SHIFT overview |
| `zoom_slide` | `zoom_slide` (a horizontal zoom's running step over the main pads; the slide is the trailing `z`) | the marker editor, the audio clip view |
| `scroll_slide` | `scroll_slide` (a horizontal scroll's running step over the main pads; the slide is the trailing `s`) | the audio clip view |
| `audio_clip` | `clip_markers` (`ClipMarkers`: the start and end markers, lit or dim, and the grey past the end) | the audio clip view |
| `clip_sidebar` | `clip_sidebar` (`ClipSidebar`: an instrument clip's mute and audition pads per row with the edited row's blink, or both columns black, and the session macros in the first while SESSION is held) | the audio clip view; the rows for the instrument clip scene (scene branch) |
| `note_grid` | `note_grid` (`NoteGrid`: each row's notes, the accidentals behind an in-scale row, the undefined area, the note editor's held and pulsing notes, the tick squares) | the instrument clip scene (scene branch) |
| `favourites` | `favourites` (`FavouritePads`: the favourites row's colours, the bank row's beneath it or none, and the favourite and bank to flash; returns each row's `Response`) | the file browser |
| `automation` | `automation` (`AutomationGrid`: the overview's marks, the param editor's value bars, the note editor's velocity bars or its fold's pads, each editor's undefined area, and the context's clip or track sidebar) |  |

Specs: `tests/unit/ui/views/grid/`.
