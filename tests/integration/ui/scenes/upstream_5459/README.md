# #5459's automation view rows

Upstream main's #5459 (at `2516a216c`) adds 76 rows to `AutomationViewTests`: each drives the automation view and
checks the pads, the knobs' rings and the screen. Here, each row is a leg of the same name on the scene rig (`RootRun`),
so `grep` for a row's name finds its leg. A failing row is a bug, fixed in a commit of its own with that row as its
spec.

| Spec | Rows | What they cover |
| --- | --- | --- |
| `editor_basics_spec.cpp` | 26 | pads, ramps, gold knobs, pad selection, shift, copy and paste, delete, length, the overview, routes, kits, MIDI CCs, the arrangement's editor and its wrap |
| `clip_view_defaults_spec.cpp` | 3 | the clip view's shift, clear and nudge leave automation alone |
| `paging_undo_spec.cpp` | 7 | a two-page clip, zoom, scroll, paste across pages, undo and redo, undo in pad selection |
| `save_reopen_spec.cpp` | 1 | a lane drawn in the view survives the clip view and a save |
| `playback_spec.cpp` | 3 | playback plays each step and a ramp; a knob turned while recording |
| `entering_spec.cpp` | 36 | automation entered during playback, on 18 lanes with interpolation on and off: one walk (main's `enterAutomationDuringPlayback`) over a table of lanes |

`main_editor.h` is main's editor fixture: a clip 192 ticks long at 12 a column, its parameter chosen as main's
`ParamEditor` chooses it, and main's `misrendered()` (in `support/automation_view_check.h`, with
`name_misrendered()` for the screen's parameter name). `playback.h` plays the rig's clock tick by tick. The rig renders
no audio, so each block steps the output's interpolation itself, as its render would.

Run one spec:

    GOLDEN_SCENARIO=scenes_spec SCENES_SPEC=upstream_5459/<name>_spec SCENES_SPEC_CARD=tests/fixtures/card \
        ./build/cargo-harness/harness/golden_vt_render

## Rows that found bugs

- `ARoutesPadsRunFromMinusFiftyToFifty`: a held route pad's screen showed the first press's depth (fixed in
  `667414198e`).
- `ALongPressInPadSelectionModeSelectsTwoPads`: a pad pressed inside a selected range kept showing the range's ends
  (fixed in `2d2e8761aa`).

## Where a leg departs from main's row

- **Deleting automation.** The two delete rows assert #5425's layered value (the clip's value under the lane), not
  main's last pad's value. Next follows #5425's model.
- **Rig setup.** Notes past the clip's 192-tick end are trimmed; main's fixture clip holds none. The arrangement is
  resized to main's 192 ticks.
- **Choosing a parameter.** The cable rows choose LFO1 → pan from outside the view, as main's `ParamEditor` does. The
  kit row turns Affect Entire on directly.
- **The save row** is the host's JSON save and load, with the lane read from the loaded song. The rig cannot swap a
  loaded song in under a running view.
- **Recording.** RECORD is driven through `playbackHandler.recordButtonPressed()`. The recorded lane, its playback
  and its undo are checked on the emulator by `tests/ui-scripts/parity-5459/w04-record-knob`.
  `w01`–`w03` cover a cable press, a range's middle and a record arm.
- **When the screen is checked.** Main forces `displayAutomation()` one tick on. The device redraws when the playing
  value changes, so the walk plays on until it does, at most 18 ticks.
- **Knob turns** are fed as one event of N detents. Separate taps would be spread across ticks.
- **The play cursor.** The arrangement editor's play cursor column (a whole white column) is not part of main's pad
  image, so the grid check leaves it out.
