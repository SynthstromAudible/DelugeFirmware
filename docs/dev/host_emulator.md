# The emulator

`dbt sim` runs the firmware on your computer, in a window that looks and plays like a Deluge: the OLED, the pad
grid, the buttons, encoders and LEDs, audio through your speakers, and DIN MIDI over virtual ports.

```sh
./dbt sim                          # an empty card
./dbt sim --card ~/Deluge/card     # a card directory: loaded at boot, written back when the window closes
./dbt sim --card card.img          # a FAT image file, used in place
```

## What runs

One process. The firmware is the same C++ app and Rust BSP the device runs, built for the host: the app runs on
the Rust BSP's Embassy executors (the audio task on its own preemptive `deluge-audio` thread, as the audio interrupt
is on the device), and the BSP's host arms talk to deluge-sdk's desktop simulator instead of peripherals.

| On the device | In the emulator |
|---|---|
| The PIC (pads, buttons, LEDs, gold knobs) | `src/platform/device/src/sim_panel.rs`'s virtual PIC: the pad framebuffer, scrolls and LEDs the simulator draws; pad and button presses come back as PIC bytes |
| The OLED | Each frame goes to the window |
| The encoders | Turns land as quadrature edges, two a detent |
| The codec | `sim_panel::render_block`: a block is rendered whenever the simulator's audio output has room, so the audio device paces the app in real time |
| DIN MIDI | The simulator's virtual ports, "Deluge Sim In" and "Deluge Sim Out" |
| The SD card | A memory disk (`deluge_bsp::sd`), formatted FAT32, or an image file |

The window, the panel contract and the audio bridge live in deluge-sdk (`deluge-simulator` with its `link` module, and
the `deluge_bsp::host_panel` hook the BSP's peripherals call on the host), so any program on the Deluge's hardware
can use them. This repository keeps its glue: the `sim` feature of `src/platform/device` (`sim_panel.rs`, the panel behind
`deluge_bsp::host_panel`, adapted from deluge-sdk's own; `main.rs`'s `insert_sim_card` and `start_threaded_host`, `audio_host.rs`'s
`drive_simulator`, `host_link_stubs.rs`'s DIN MIDI) and the card loader, `src/platform/device/src/storage/memory_card.rs`, which
golden_vt_render uses too.

## Building

`dbt sim` builds the C++ app's host objects in `build/host-app` (clang, the tree the gates use), then
`cargo build --release --features sim` in `src/platform/device`. `--no-build` runs the last build.

While the deluge-sdk revision this repository pins lacks the simulator, the build needs a sibling `../deluge-sdk`
checkout on that branch and `src/platform/device/local-sdk.toml` pointing at it; `dbt sim` uses the override when the file
exists and leaves the root `Cargo.lock` as it found it.

## The card

- `--card <directory>`: the directory's files are copied onto a memory disk at boot. When the window closes, every
  file that is new or changed on the card is written back, and a file deleted on the card is removed from the
  directory, unless the directory's copy changed while the emulator ran, which is kept. Each change is printed.
- `--card <file>`: a FAT image, read and written in place.
- No `--card`: an empty formatted card, so settings and saves work, and nothing is kept.

## Options

| Option | |
|---|---|
| `--audio-out <wav>` | Record the output |
| `--audio-in <wav>` | Feed a WAV (looped) as the input instead of the input device |
| `--hardware [port]` | Mirror the panel onto a Deluge connected over USB |
| `--headless <script> --out <dir>` | Run without a window, for tests: see below |

## Logging

The emulator prints each log record at or above its channel's level to stderr, as `[level channel] text`. Every channel
starts at its own floor (debug for most). `DELUGE_LOG` sets levels by channel name, later rules winning, with `*` for
every channel: `DELUGE_LOG='*=warn,storage=debug'` keeps storage's debug lines and only warnings elsewhere.
`DELUGE_LOG_LOCATIONS=1` ends each line with the logging call's address, which `llvm-symbolizer` turns into a file and
line. A Release build compiles every log call out, so it prints none; any other host build compiles in every level,
trace included.

`DELUGE_EVENTS_FILE=<path>` also writes every record to `<path>` as the device's event stream, with each site's
description inline, so `deluge-events` reads it with no ELF: `cargo run -q --release -p deluge-events-cli --
--perfetto host.pftrace host.events` gives a Perfetto trace of its spans, counters and log lines as a capture from
the rig does (see "Profiling" in `device_benchmarking.md`). The platform's Rust sites (`dlog`) go to the same file
through the same sink, their records described inline too, and their channels follow `DELUGE_LOG` as C++'s do. A host
stream has no heartbeat, so it carries no stats. Profile spans are at trace: `DELUGE_LOG='audio=trace,ui=trace'` records them. The trace's
times are the host's monotonic clock. The device's channel list and levels are in
`device_benchmarking.md`.

## Headless

`--headless` replays a script against the panel and writes snapshots; the audio is paced by a clock at the codec's
rate, recorded with `--audio-out`, and frames the app delivered late are reported at exit.

```text
# <ms> <command> <args>
800   pad 0 3 down          # x y down|up
850   pad 0 3 up
1500  button 35 down        # the PIC button id: 9 * y + x (PLAY is 35, SAVE 33, session view 12)
1550  button 35 up
1600  encoder 1 +1          # BSP encoder index, detents
1700  midi 90 3c 64         # bytes on the DIN input
3000  snapshot playing      # playing.png (the OLED) and playing.state (LEDs, pads, MIDI sent since the last one)
3500  quit
```

## UI scripts

The headless sim above runs on the wall clock, so its snapshots are not reproducible. The UI test harness's level-3
scripts (`tests/ui-scripts/app`, the grammar in `tests/harness/ui_script.h`) run instead on `golden_vt_render`'s
virtual clock, through the BSP's own input path, as the `ui-scripts` gate does. To run one by hand:

```sh
./dbt test -n ui-scripts
GOLDEN_SCENARIO=ui_script UI_SCRIPT=tests/ui-scripts/app/a02-menu.txt UI_SNAPSHOT_DIR=/tmp/got \
    UI_CARD=tests/fixtures/card build/cargo-harness/harness/golden_vt_render
python3 scripts/ui_snapshot_diff.py /tmp/got tests/golden/ui/app/a02-menu
```

A snapshot writes `<name>.oled0.pbm` and `<name>.state`; it shows the surface as the app last drew it, so a press due
in the snapshot's own millisecond shows in the next one. A detent is 4 quadrature edges. Only the Deluge's one panel
exists here: a script with a `board` step is skipped. A `midi HEX` step (`2000 midi 903c64`) queues those bytes on
the DIN MIDI input, which the app reads as it reads a cable's. With `UI_SNAPSHOT_MIDI` set, a snapshot also writes
`<name>.midi`, the DIN MIDI the app sent since the previous snapshot; `GOLDEN_SCENARIO_DEADLINE_S` (default 600) is
the wall-clock seconds a run may take.

`tools/ui_flows.py compare --backend host --a BIN --b BIN --out DIR FLOW_OR_DIR...` plays the flows on two such
binaries and lists every snapshot they disagree on; `tools/ui_flows.py worktree REV` builds a base binary to compare
against.

## Scenes specs

The scenes' CppSpec files (`tests/integration/ui/scenes`) link into the host app and run on `golden_vt_render`, one file per
process, from the app's own init, as the `ui-scenes-spec` gate does. A file's card is installed before boot: the
fixture card unless `tests/integration/checks/scenes_spec_cards.txt` names another (`none` for no card). To run one by
hand, or list them:

```sh
./dbt test -n ui-scenes-spec
GOLDEN_SCENARIO=scenes_spec SCENES_SPEC=menu_scene_spec build/cargo-harness/harness/golden_vt_render
GOLDEN_SCENARIO=scenes_spec SCENES_SPEC=browser_scene_spec SCENES_SPEC_CARD=tests/fixtures/scenes_spec/browser_scene \
    build/cargo-harness/harness/golden_vt_render
GOLDEN_SCENARIO=scenes_spec SCENES_SPEC=--list build/cargo-harness/harness/golden_vt_render
```

`./dbt test --update ui-scenes-spec` re-records the files' goldens. The net is temporary: as each scene moves onto
model addresses and Edits, its specs move down to unit specs.
