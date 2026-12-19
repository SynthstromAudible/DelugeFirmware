# Device scripts (the probe rig)

Level-3 UI scripts for the real Deluge on the probe rig, run with `tools/ui_flows.py`'s device backend on a
`rig-harness` image (`tools/bench_image.py --no-bench --features rig-harness`). They also run in delugemu, so the device
can be compared with the emulator running the same image (`compare --a-backend device --b-backend emu`). `d01` is
compared (`./dbt test ui-device`); `d02`, `d04` and `d05` only run on the rig (`ui-device-record`), since their
measurement is the device's: `d02` times playhead moves, `d04` the model edits of automation recorded, turned, undone
and redone, `d05` a menu setting's run of turns, undone and redone. A flow with a `midi` step runs on the rig alone (`run --backend device`).

The rig's SD card must hold the card the flows' headers name first; the emulator side images that card.

## The device checklist, by script

| Checklist item (`device-manual-checklist`) | Script |
|---|---|
| 1. The sound menu | `flows/p12-sound-menu` |
| 3. Shift + shortcut pad lands on the parameter | `flows/p07-shift-shortcuts` |
| 5. Shortcut pad flashes, pad brightness | `flows/p13-shortcut-blink`, `flows/p14-pad-brightness` |
| 10. Open/close stress | `device/d01-open-close-stress` |
| 2, 3 in the sound menu | `flows/sm01-*`, `flows/sm02-*` |

Still by hand: how the encoders feel (6), the OLED's look beyond its pixels (4), audio during browsing (7), MIDI
learn with a controller (8, until the rig's USB-MIDI enumerates), the screensaver (9), a 7-segment Deluge (11).
