# Measuring on the device

How to answer "is this faster, and where does the time go" on the J-Trace rig, with the tools in
`tools/`. Each tool's `--help` and module docstring has the details; this is the workflow.

## The rig

A Raspberry Pi holds the J-Trace PRO and runs `JLinkRemoteServerCLExe`; the tools reach the probe
through it (`--select IP=<host>`, and `--host`, which defaults to `$DELUGE_PROBE_HOST`).
`tools/rig.py restart` recovers a wedged probe and starts the server; `tools/rig.py park` leaves the
panel dark when you are done; `tools/rig.py stop` frees the probe. A dropped connection is usually the
network to the Pi, not the rig: retry.

One run has the rig at a time. Each of these tools holds a lock on the Pi while it runs
(`tools/rig_lock.py`), which every checkout and machine sees: `tools/rig.py status` says who has it, what
for and since when. A second run is refused with exit code 75 and the holder's name: that is not a dropped
connection, so wait (`--wait`, or `DELUGE_RIG_WAIT=1`) rather than retry. A holder that dies, or goes
silent for 30 seconds, lets go. Tools from a checkout without the lock neither take it nor see it.

**What comes over RTT.** deluge-sdk's event emitter (`deluge-events-emit`) owns the image's RTT block: up 0 carries
the event stream, up 1 text (the HAL's fault reports), and down 0 takes the host's lines (level commands; the rig
harness's gestures). J-Link's RTT telnet port, which `deluge_jlink.py` reads, serves up 0 only: after a fault, read up
1 with `tools/openocd_rtt.py ELF --channel 1` (it reads RTT over OpenOCD without halting the core). The device writes one binary event stream on up 0: framed records the image's
`.deluge.sites` section describes, Rust `log` records, text, heartbeats, panics and contract violations with their
backtraces ([contracts.md](contracts.md)). `tools/deluge-events` (deluge-sdk's `deluge-events-tool`, at the SDK pin)
decodes it against the image's ELF (`--json` for one event per line, `--meta` to keep the heartbeats), and `dbt debug-view` shows it live ("Watching the stream", below); the capture links
(`deluge_jlink.py`, `rig_session.py`, and the tools that run them) read through it. `deluge_jlink.py --save-stream
FILE` keeps the stream for decoding later. An image without the build-id note, built before the stream, is read as
plain text. `deluge_run.py` (probe-rs) only loads and launches: it reads no RTT.

**Events, not lines.** The DSP bench's, the stream bench's and the boot's reports are events: a site whose format
starts with the event's name (`STREAM-BENCH-PHASE phase={phase} ms={ms} ...`), or a Rust `log` message that does
(`BENCH-PARKED`). The decoder's `--json` names each event (`"event"`, the format's first word,
`[A-Z][A-Z0-9-]*`) and gives its arguments as `"fields"`, so a tool reads an event by its name and its fields by
theirs, never by matching text. Captures are saved as `.events.jsonl`, one event per line. `tools/device_events.py`
lists the events the tools read and the fields each reads, and the `device-events-contract` gate holds the sources to
that list: to add or rename a field, change the site, `device_events.py` and the tool together.

For a capture by hand, `deluge_jlink.py`'s `--until-event NAME` stops at the first event of that name, `--fail-on-event
NAME` fails on one (`panic` names a panic, `CONTRACT` a contract violation), and `--save-events FILE` writes the events
as JSONL; `--until` and `--fail-on` still match the display lines.

**Archived ELFs.** The decoder needs the ELF the device runs, found by the build id in the stream's heartbeats. CI
uploads each firmware build's ELF as the artifact `deluge-elf-<build id>`, and a release carries it as the asset
`<build id>.elf`. Fetch one into a directory (`gh run download --repo <repo> --name deluge-elf-<build id> --dir DIR`,
or the release asset) and give `tools/deluge-events` the directory with `--elf-dir DIR` or `$DELUGE_ELF_ARCHIVE`: it
looks for `<build id>.elf` there before scanning the directory's ELFs.

**Channel levels.** Each log channel has a runtime level, set by the hash of its name (32-bit FNV-1a).
`tools/deluge-events --elf X --channels` lists an image's channels with their hashes. The app logs on one channel per
area, each declared in a `<area>_log.h` beside its code: `storage`, `sample`, `model`, `playback`, `audio`, `midi`,
`hid`, `ui`, `util`, `fault`, `memory`, `runtime`, `boot`, `settings`, `bench` and `debug`, with `stream_bench` in the
stream bench's image. A line's level follows its text: a failure is warn, a refused edit info, the rest debug. The Rust
`log` calls are one channel, `rust`. To set a level over RTT, give `deluge_jlink.py` `--level storage=warn` (repeatable;
the levels are trace, debug, info, warn, error and off), or type `L <hash> <level>` on the J-Link RTT telnet port, with
the level as a digit from 0 (trace) to 5 (off). The rig harness reads the same lines among its gestures, and
`DeviceSession.set_level` sends one. The device answers with `CHANNEL-LEVEL hash=… level=… records=N`, N being the
number of records it set. A missing answer is unconfirmed, not failed: the answer is an info record on the `rust`
channel, so with `rust` at warn or above, the command that sets it included, there is none. A runtime level cannot bring
back a call below the channel's compile-time floor: that call is not in the image.

**The MIDI debug cable.** Without a probe, the event ring reaches the host over MIDI. `./dbt sysex-logging --elf
<the image's ELF> [--level storage=warn ...]` turns the drain on, and the device then sends the ring's frames as sysex
(debug namespace, command `41`, the frames packed 8 bits to 7). The task passes them to `deluge-events`, which prints
the events as a probe capture would. The cable and a probe are exclusive readers: the frames the cable takes are gone
from the ring. The device says `EVENTS-DRAIN on=true` before it starts, and `deluge_jlink.py` warns when it sees that.
The probe keeps reading the ring for 10 to 12 s after its session ends (`device_check.py --no-park`, say), so the
cable misses what is logged in that time; a new J-Link session stops it at once.
A DIN cable carries about 3 KB/s, so a busy stream drops frames there; the drop frames show where.

**A halt on request.** Debug subcommand 5 (`F0 00 21 7B 01 03 05 F7`) makes an alpha or beta image fail a contract
check, `SYSEX-HALT requested`, so a rig can watch a halt end to end: the `CONTRACT` event, its `BACKTRACE`, the halt
screen and the pad report, then no more heartbeats. Subcommand 0 (`… 03 00 01 F7` on, `… 03 00 00 F7` off) turns the
debug cable on and off, and 4 sets a channel's level (above).

**Do not halt or attach to an image that booted from the app slot, or to the loader in its first seconds.** A halt there
can leave the loader stuck with interrupts masked (it then stops serving USB), and a gdb attach
(`deluge_jlink.py --no-load`) to a slot-booted image that is reading the SD card has crashed it each time. The probe
loads (`deluge_jlink.py`, `device_check.py`, `deluge_trace.py`) halt the running image only for the trace-pin preflight,
then reset it into the loader's hold for the probe, which is safe. After `rig_flash.py`, reset with a bare nRESET when
the next step needs the loader or the app undisturbed, and read a slot boot's RTT through a probe session that does not
halt the core.

## Does it boot? `tools/device_check.py`

`tools/device_check.py [ELF]` boots an image once and reports, as JSON with exit code 0/1: the times of the
`BOOT-MAIN-LOOP` and `BOOT-FIRST-FRAME` events, boot errors (panics, freezes, error-level events), SDRAM ready
(`sdram_ready`), the settings reads (`FLASH-SETTINGS`, `CARD-SETTINGS`), and memory. It paints the program stack
before the core starts; the image's memory-report job sees the paint and logs `MEM` events with each heap's free
bytes, their low-water mark, and the stack's high-water mark. It
parks the panel and stops the server afterwards unless `--no-park`.

## Installing a loader or an app: `tools/rig_flash.py`

Nobody presses the rig's buttons, so a loader or an app goes in over the probe:

    tools/rig_flash.py backup DIR [--force] [--against FULL-FLASH.bin]
    tools/rig_flash.py write FILE.uf2 [--no-reset] [--confirm-loader]
    tools/rig_flash.py reset
    tools/rig_flash.py wdt-reset
    tools/rig_flash.py restore DIR [--no-reset] [--confirm-loader]

`write` loads the SDK's slot writer (deluge-sdk `hw-tests/slot-writer`; `--writer` or `$DELUGE_SLOT_WRITER`) straight
into RAM, uploads the file to SDRAM and has the writer run the app-loader's own `USB UPDATE` checks and flash stores
over it. The file's family decides where it goes: an app into the app slot, a loader into the boot slot the writer
does not keep. Each write is read back. The writer then resets the board through the watchdog (`--no-reset` leaves it
idle). The tool reports what booted: the core's PC and mode, the probe mailbox, stage-0's boot-info word, and both
boot slots' sequence and confirm words. The loader clears the boot-info word as it starts, so it mostly reads 0; the
confirm words then say what booted. The exit codes:

| Code | Meaning |
|---|---|
| 0 | written, backed up or reset |
| 1 | the writer refused |
| 2 | the tool refused: no backup, a backup that no longer matches, a bad file, the trace pins |
| 3 | the probe or the link failed |
| 4 | usage |
| 75 | another run holds the rig (`tools/rig_lock.py`; `--wait` waits) |

- **Backup first.** `backup DIR` reads stage-0's block, both boot slots and the app slot through the flash window,
  each twice, and keeps them only when both reads agree. Their sizes and SHA-256s go in `DIR/manifest.json`, and each
  SHA-256 beside its file too (`stage0.bin.sha256`, for `sha256sum -c`). A DIR
  that already holds a backup is refused without `--force`. With `--against`, each region must also match its slice
  of a full-flash image. `write` keeps its backup in `.superpowers/estate/dapp-v2-rig/flash-backup/` of the main
  checkout (`--estate`). When that dir is missing or empty, `write` takes the backup itself before it writes. When
  the backup there no longer matches its manifest, `write` refuses and leaves it as it is: the flash may have changed
  since it was taken.
- **Stage-0 is never written.** Every erase and program the writer makes goes through `deluge_loader::store`'s guard,
  the same one the app-loader's stores use. The guard refuses any range that starts below boot slot A (flash offset
  `0x010000`; stage-0's block is `0x000000..0x010000`), and any range not wholly inside one boot slot or the app slot.
  An erase is judged by the whole 64 KB blocks it touches. The tool itself writes only RAM and the probe's registers.
- **The trace pins.** Before it loads anything, `write` runs a probe load's trace-pin preflight
  (`tools/probe_load.py`): it clears pins that hold the flash, and refuses when the flash still reads all 0xFF.
- **The result.** The writer prints `SLOT-WRITER OK target=<loader|app> slot=<A|B|app> ...` or
  `SLOT-WRITER REFUSED code=<n> <reason>` on RTT. It also writes a result block at `0x2000F220` in data-retention RAM,
  which the watchdog reset keeps, away from the probe mailbox at `0x2000F000..0x2000F110`. The block's first word is
  `SWRD` ready, `SWBZ` busy, `SWOK` done or `SWNO` refused; the refusal code, the target, the flash offset, the bytes
  and a loader's sequence follow. A J-Link reads it afterwards with `mem32 0x6000F220 6`. The layout and the codes are
  in `tools/rig_flash.py`'s docstring and the writer's module docs.
- **A new loader and the watchdog.** Stage-0 reads a watchdog reset as a killed boot. So it rolls back from the
  pending loader just written, at the reset that follows the write. To give the new loader its try, write it with
  `--no-reset`, then run `reset`. `reset` clears WOVF and pulses nRESET through J-Link Commander (`JLinkExe`,
  `--commander`); nRESET is on the debug header's pin 10. Stage-0 reads that as a power-on reset, so the pending
  loader gets its try, with the A/B rollback intact. `reset` pulses only once WRCSR reads back with WOVF clear. If
  the pulse fails, a second `JLinkExe` run lets nRESET go and logs the pins, and the tool says whether that worked.
  `reset` says whether each pending slot confirmed itself. Where
  nRESET cannot be pulsed, `--confirm-loader` has the writer confirm the loader as the loader confirms itself, so
  stage-0 boots it at the writer's reset, with no rollback from it.
- **The protection.** A loader write lifts the boot region's protection, as the loader's self-update does. While the
  lock-down is armed (a `flash-protect` loader launched an app since the flash last lost power), the writer refuses
  with code 23: power-cycle the Deluge.

Recovery, when a written loader does not start:

- **A/B rollback.** Stage-0 boots the newest valid boot slot, and falls back to the other valid slot from a pending one
  the watchdog killed. Stage-0 does not start the watchdog. A pending slot's loader shim does, at its longest timeout
  (about 125 ms), and the loader kicks it until it confirms. So a pending loader that hangs is reset, and stage-0 rolls
  back on its own. `wdt-reset` makes that reset from the probe, after the trace-pin preflight and under the rig lock,
  for a hang the watchdog does not catch. The writer never writes the newest confirmed slot, so there is always a
  confirmed loader to fall back to. A loader written with `--confirm-loader` has no such fallback.
- **A rescue image in RAM.** The slot writer runs from RAM whatever the flash holds: `restore DIR` writes the
  backed-up loader back as the newest. It refuses a loader restore that would end in the writer's watchdog reset
  unconfirmed, which stage-0 would roll back from at once: pass `--confirm-loader` to boot it at that reset, or
  `--no-reset` and then `reset` to give it its try. `restore` is for recovery only. It skips a backed-up app slot
  holding no v2 image, so a restored v1 loader sits beside whatever v2 app was written last. A known-good app-loader
  ELF can be loaded straight into RAM the same way, with the halt-only reset and `load`
  (`rig_flash.ram_load_commands()`, or `deluge-load` in `scripts/debug/gdbinit` through OpenOCD). That works only
  for an image wholly in SRAM: `deluge-load` refuses an ELF with SDRAM content (the firmware), which goes through the
  app-loader with `tools/deluge_jlink.py`.

## The loader's settings: `tools/rig_settings.py`

USB dev upload needs the loader's dev mode on, which is a setting on the loader's `SETTINGS` screen. Nobody presses
the rig's buttons, so the probe sets it:

    tools/rig_settings.py backup DIR [--force]
    tools/rig_settings.py show
    tools/rig_settings.py dev-mode on|off [--reset] [--estate DIR]
    tools/rig_settings.py restore DIR [--reset]

The loader keeps its settings as a 12-byte record (`DSET`, version 2, flags bit 0 dev mode, the auto-boot byte, a
CRC-32) at the start of the 64 KB settings sector at flash offset `0x3C0000`. `dev-mode` and `restore` load the SDK's
settings writer (deluge-sdk `hw-tests/settings-writer`; `--writer` or `$DELUGE_SETTINGS_WRITER`) straight into RAM, as
`rig_flash.py write` loads the slot writer. The writer changes the sector through the write the loader's `SETTINGS`
screen makes (`deluge_loader::settings`): the sector erased through the BSP's guarded flash map, the encoded record
programmed and read back. It writes nothing else, and the tool itself writes only RAM. The exit codes are
`rig_flash.py`'s.

- **Backup first.** `backup DIR` reads the sector through the uncached mirror of the flash window, twice, and keeps it
  only when both reads agree, with its SHA-256 in `DIR/manifest.json` and `DIR/settings.bin.sha256`. It is
  `rig_flash.py`'s backup, so it never replaces a backup without `--force`, and a failed `--force` keeps the old one.
  `dev-mode` refuses unless the estate dir (`--estate`, `.superpowers/estate/dapp-v2-rig/` in the main checkout)
  holds a backup in `settings-backup/` that still matches its manifest.
- **`show`** decodes the record as the loader does, or says the sector is blank or the record invalid (the loader then
  reads its defaults: dev mode off, auto-boot 5 s).
- **`dev-mode on|off`** sets dev mode on the stored settings and keeps the auto-boot; a blank or invalid record starts
  from the defaults. The sector is read back and decoded after the writer answers, and the tool fails (exit 1) unless
  it now holds dev mode as asked.
- **`restore DIR`** checks the backup's SHA-256, then writes a record that decodes back through the writer's
  WRITE-RECORD, or an all-0xFF sector through its ERASE. It refuses a backup that is neither. The sector read back must
  match the backup.
- **The reset.** The loader reads its settings as it boots, and the writer idles after its answer, so reset the board
  afterwards: `tools/rig_flash.py reset` (WOVF cleared, then nRESET, which stage-0 reads as a power-on reset). `--reset`
  has the writer reset through the watchdog instead; stage-0 reads that as a killed boot, which rolls back from a
  pending boot slot.
- **The result.** The writer prints `SETTINGS-WRITER OK ...` or `SETTINGS-WRITER REFUSED code=<n> <reason>` on RTT,
  with the sector's record before and after. Its request block is at `0x2000F300` and its result block at `0x2000F320`,
  in data-retention RAM clear of the probe mailbox and the slot writer's blocks. The layout and the codes are in
  `tools/rig_settings.py`'s docstring and the writer's module docs.

## Driving the panel from a script: the rig harness

A `rig-harness` image takes level-3 UI scripts' gestures and reports what its panel shows, over RTT, so a
script runs on the real Deluge with nobody at it:

1. Build it: `tools/bench_image.py --out harness.elf --no-bench --features rig-harness`. The feature is never in
   a shipping image; its images link with an 80 KiB SRAM heap floor instead of 100 KiB, as every image that is
   never shipped does (the DSP and streaming benches, the trace log floor, `usb-rings-sdram`).
2. Check it boots: `tools/device_check.py harness.elf --expect-harness`.
3. Compare it with delugemu: `tools/ui_flows.py compare --a-backend device --b-backend emu --build harness.elf
   --out DIR flows…` (the card is the one the flows' headers name); `./dbt test ui-device` runs the device flows this
   way. It reads the rig's settings sector for delugemu's starting flash (read only), runs the device one flow at a
   time and then delugemu, and prints each differing snapshot. `run --backend device` plays flows on the rig alone
   (`ui-device-record`); flows with `midi` steps (sent with `amidi` on the probe host, `--midi-port`) need it.

The protocol: the device writes numbered `@` lines as text events in the stream on RTT up channel 0, between its
log events (the OLED, pad columns, LEDs, gold rings, flashes and PIC settings as the app sent them;
`peripherals/rig_harness/wire.rs`), and reads command lines from down channel 0 (`input.rs`). The session reads the
stream through its decoder as JSON, so the `@` lines arrive as text events among the others, and it starts once the
app's `BOOT-MAIN-LOOP` event arrives. `tools/rig_session.py`'s `DeviceSession` turns that
into the session `tools/ui_flows/backends/emu.py` drives, with its clock counted from when it attached. A gap in the
numbering, a refused command or a silent device stops the run. What it cannot show as delugemu does: pads the
PIC moves itself during a scroll animation. A run of the 18 `flows/` scripts takes about 12 minutes; a script
whose run fails on the link (the probe server not restarting, the device going silent) is retried once.

## 1. Build the images

```sh
tools/bench_image.py --out .superpowers/stream-bench-before.elf
tools/bench_image.py --out .superpowers/stream-bench-after.elf --sdk ~/path/to/sdk-worktree
```

Each builds RelWithDebInfo with `DELUGE_STREAM_BENCH=ON`. `--sdk` builds against another deluge-sdk
checkout for that build only. Afterwards the tree is as it was: `local-sdk.toml`, the root `Cargo.lock` and
the bench option are restored. The songs the bench plays are CMake cache values
(`--define DELUGE_STREAM_BENCH_SONG_A=SONGS/...`), paths as on the card.

The bench (`src/deluge/bench/stream_bench.cpp`) loads song A, idles, plays it, then loads song B while
it plays, and reports `STREAM-BENCH-*` events per phase (`src/deluge/bench/stream_bench.h` lists them).

## 2. Run them, several times, interleaved

```sh
tools/stream_bench_matrix.py run --name readahead --rounds 3 \
    --image before=.superpowers/stream-bench-before.elf \
    --image after=.superpowers/stream-bench-after.elf
```

One run of each image per round, in turn, so drift on the rig hits both alike. Each run's events
(`stream-*.events.jsonl`) and tables land in `.superpowers/estate/bench/matrix-<date>-<sha>-<name>/<label>-<round>/`, and the
rig is parked at the end. One run is not evidence: differences under a few percent are inside the
run-to-run spread.

## 3. Compare

```sh
tools/stream_bench_matrix.py summarise DIR --compare before after --match 'armed|fill\.mean'
```

Per image, each metric's mean ± standard deviation [min–max]; with `--compare`, the difference and
whether the two images' ranges are **apart** or overlap. Metrics come from the phase histograms, the
underruns, every `STREAM-BENCH-<TAG>` event with a `phase` field, the load phases and the arm time,
any other named event's numeric fields, and any Rust log message or text line of the form `TAG key=value ...` (so a
temporary site or `log::info!` with that shape is summarised with no parser change).

`tools/stream_bench.py --from-capture FILE --out DIR` re-reads a saved capture (its `.events.jsonl`).

## 4. Find where the time goes

The bench's own events time what they name; add a temporary site, `"TAG key={key}"_f`, where you need a
finer split, and compare images as above.

For a profile, the PTM trace:

```sh
tools/deluge_trace/deluge_trace.py run --elf IMAGE.elf --text --profile \
    --until 'TRACE-STOP' --focus 'LoadSongUI::'
tools/deluge_trace/deluge_trace.py profile RUN_DIR --elf IMAGE.elf --focus REGEX
```

with a temporary `deluge_log("TRACE-STOP\n")` (`libdeluge/system.h`, a text record) where the trace should end. The
capture reads the stream undecoded on the Pi, so `--until` and `--fail-on` match the text a text record, a Rust log
record or a panic carries; a site carries only its arguments, so no pattern matches one (the bench's own events among
them).

It stops the rig's JLinkRemoteServer for the capture, which opens the probe on the Pi and reads no RTT while the
server runs, and starts it again afterwards.
It traces until the RTT text matches and keeps the newest part of the trace, then reports self and
inclusive cycles per function and, under `--focus`, the time by direct callee. Self times are exact
for what the trace saw. Call stacks are rebuilt from the trace's calls and returns, so they need a
trace that keeps sync: while audio plays, its tight loops overflow the trace port, and the report
then says how much of the time ran after a gap. Trace a narrower `--range` (the code in question)
for the stacks to hold; `--function NAME` without `--profile` gives per-instruction timing of one
function instead.

**Watching the stream: `dbt debug-view`.** `./dbt debug-view` builds the device dev image (`relwithdebinfo`, or the
configuration named; `--file ELF` for one already built), loads it on the rig over J-Link (`--jlink SELECT` for
another probe, `--usb` for a unit in dev mode on this machine, `--no-upload` to attach to what runs, decoding with the
ELF built last or `--file`'s, which must be the running image's) and opens
deluge-sdk's debug view (`cargo deluge view`, from the SDK at the pin; its README in `tools/cargo-deluge` says what the
page shows). The page has the log with its query box; the spans, counters and stats on one timeline; each channel's
level, sent to the device, which confirms it; a fault's backtrace with what the halted core's ring still held; and a
Perfetto export of what it shows. The view records the stream into `build/view-captures/`; `cargo deluge view --open
<capture>`, run in a deluge-sdk checkout (or with cargo-deluge installed), replays one with no device. Against the rig
(a probe selected by `IP=`) it holds the rig's lock while it runs (`--wait` waits for it); restart
the rig first if a previous session wedged the probe (`tools/rig.py restart`), and park it after (`tools/rig.py
park`). After `--` go the view's page options: `--no-open` prints the page's URL instead of opening a browser, `--http-port`
and `--host` choose where the page is served; the task refuses there the options it sets itself. The
capture links (`deluge_jlink.py`, `rig_session.py`) stay the tools' and the benches' way in.

What the trace, the PMU and the L2 cache's counters can each see, how they connect on the chip, and how to combine
them for a cache question: [debug_and_trace.md](debug_and_trace.md).

### Profiling: spans, counters and stats in Perfetto

`deluge.base.profile` (`src/base/profile.cppm`) marks where time goes, in the event stream the log uses. A channel
type gives `span("name {arg}"_f, args…)`, whose result ends the span when it leaves scope, and `count("name"_f,
value)`, a counter track's sample. `profile::add<"channel", "name">(value)` adds a sample to a stat: count, min, max
and sum. All three are at trace level on their channel. Below the image's `DELUGE_LOG_FLOOR` they are nothing, and
the default floor on the device is debug, so a profiling image is built with `-DDELUGE_LOG_FLOOR=trace`. Below a
channel's runtime level a span costs about 12 cycles.

The channels:

| channel | what it marks |
| --- | --- |
| `audio` | each block (`block`), the players' block work (`players`), the master chain (`master`); the render stats (below) |
| `audio_detail` | each output (`output {name}`), track chain (`track chain`) and sound's effects (`sound fx`) |
| `ui` | the pad pass (`grid`) and the OLED pass (`oled`) that draw |

The platform's Rust code has the same sites through deluge-sdk's `dlog` crate (its `crates/dlog/README.md`): log lines,
closure spans, instrumented futures, counters and stats, on its own channels (a channel of the same name in C++ is the
same channel), and the emitter's two, `tasks` and `rust`:

| channel | what it marks |
| --- | --- |
| `audio` | each render of the drive (`render`), around the app's block |
| `audio_timing` | stats only: the render's time and queue, the render task's wake lateness, the drive's overruns, the USB audio streams (see "Audio timing") |
| `storage` | the streaming fill: each pop (`pop`), and each chunk (`chunk`) with its `begin`, `read` (an instrumented future: a slice per poll) and `finish`; the audio loader's slow opens (`LOADER-OPEN`) |
| `usb` | the USB0 interrupt handler (`interrupt`) |
| `platform` | the gate timer's handler (`gate timer`) |
| `tasks` | the emitter's: the Embassy executors' task frames (see below); off until raised |
| `rust` | the emitter's: the `log` crate's calls |

**Interrupts get tracks at the trace floor.** A span inside an interrupt handler is on that interrupt's own track, `irq <n>`, not the
tier it interrupted. Each GIC interrupt the platform registers takes a context id from 16 (at most 112), and the stream
names them (`IRQ_SLOT` frames at boot and at each heartbeat, so a capture that starts late still learns them). The
audio and storage executors' SGIs take none: their work is their tiers'. The hook that tells the emitter an interrupt
was entered is the HAL's `trace` feature (`rza1-hal`), which the trace floor turns on: below it no interrupt pays for
the lookup, and there are no spans to place.

**Tasks get tracks at the trace floor, on request.** At `DELUGE_LOG_FLOOR=trace` the Embassy executors can report each
task's spawn, wakes, polls and end (`TASK` frames), while the `tasks` channel is at trace (`--level tasks=trace`; it
starts at debug, so the stream bench and other captures carry none). `deluge-events` names each task by its ELF symbol
and draws its polls as slices on track `task <name>`, under its executor's (`EXECUTOR`, `AUDIO_EXEC`, `STREAM_EXEC`),
and the time from a wake to the next poll as counter `<name> wait us`: how long a ready task waited for its executor.
Other images carry no hooks. The frames come at a few hundred kilobytes a second, more than the probe's RTT link
drains, so a capture with them drops frames (the heartbeats count them): raise `tasks` for a short look, with few other
channels, and expect gaps.

The platform's sites cost a little more than C++'s (the same bench case, `deluge_trace_bench_platform`, cycles per
call): a written log line about 1,700 against C++'s 1,440, a span about 4,400 against 3,900, a counter about 1,770
against 1,470, a stat add 48 against 12 (its record's fields are atomics). Gated, both cost a cycle or two.

What it costs at trace, measured on the rig (`DELUGE_DSP_BENCH_CASES=profile`, A9 at 396.77 MHz): a log line or a
counter about 1,430 cycles (3.6 µs), a span (its begin and its end) about 3,400 (8.6 µs), a stat add 14. Reading the
clock is 570 of a frame's cycles. `audio`'s three spans a block are under 1% of a 128-frame block; `audio_detail`
has a span per output and per chain, a few percent of a block, so turn it on only to look inside a block.

Capture with the channels at trace, then write the trace:

```sh
tools/bench_image.py --out .superpowers/profile.elf   # the stream bench, at DELUGE_LOG_FLOOR=trace
python3 tools/deluge_jlink.py .superpowers/profile.elf --select IP=pi-top --timeout 120 --quiet \
    --level audio=trace --level ui=trace --save-stream play.stream --until-event STREAM-BENCH-DONE
cargo run -q --release -p deluge-events-cli -- --elf .superpowers/profile.elf --perfetto play.pftrace play.stream
```

and open `play.pftrace` at ui.perfetto.dev. Each execution context is a track: `audio` (the audio tier),
`storage` and `interaction`; a span sits on the track of the context it ran in. Counters and stats are counter tracks named by channel and name (a stat's mean and max are two), and log lines are instants on a `log` track. The stream's heartbeats carry its drop count: a capture with the
audio channel at trace drops nothing over the probe's RTT link.

A stat on a channel at trace is reported at each heartbeat, then reset. The render's stats
(`src/deluge/processing/engines/render_stats.h`) are voice render cycles and frames by voice kind, Sound patching,
note-ons, the players' block work, the voices the cull and the voice budget took, and the CPU direness. The stream
bench turns the heartbeat's reports off (`deluge_stats_set_reporting`) and takes the stats per phase for its
`STREAM-BENCH-RENDER` and `STREAM-BENCH-VOICEKIND` lines, so a stream-bench capture has no stat counter tracks: its
render stats are in those lines.

Main's own A/B bench lives in a shared clone of `main` (see the memory notes). An image built there before the
event stream writes text lines, which this checkout's tools do not parse: read its captures with that clone's own
`tools/stream_bench.py`.

## Audio timing

At the trace log floor (every stream-bench image is at it) the device BSP keeps stats on the `audio_timing` channel of
what each render cost against the queue it had: `render us` (each render's time: its count is the renders, its sum
the time, its max the worst), `render frames`, `render queued` (the frames queued for the codec when a render
began: its min is the closest the queue came to running dry), `render late frames` and `render overruns` (for a
render the codec caught up with, how far it ran past the write cursor, and one per such render), `wake late us` (how
much longer than one block after its previous wake the render task woke: how long the audio tier was held off) and
`drive overruns` (blocks the codec reached unwritten, as the drive counts them, a stall that lapped the ring
included). The drive renders fixed 128-frame blocks, three queued. Each render is also an `audio` span, `render`,
around the app's block (the engine's `block` span inside it), seen with `audio` at trace.

The USB audio streams' stats sit beside them: `usb in packets` and `usb in frames` (queued for the host), `usb in
stops` (how often the DMA to the host ran dry and was started again), `usb in ahead` (its min and max are the fewest
and most packets queued when one was added), `usb out frames` (from the host), and `usb interrupt us`, the USB
interrupt's whole time (control requests and MIDI; the voices' measured costs leave it out, `deluge_work_cycle_count`).
They read zero until a host streams: run `arecord` and `aplay` on the device from the probe host. The report's `lost
frames`, the frames sent less the frames received, is loss only while that host follows our implicit feedback.

A stat keeps only a count, min, max and sum, so the old per-interval line's render-time and render-size histograms,
the time-against-size fit's sums and the worst render's size are gone until a bucketed stat lands; `overhead` below
still fits from two captures' means. The stream bench reports the stats at each phase's start
(`STREAM-BENCH-PHASE-START`, flushing what came before) and at its end, and `stream_bench.py` runs the capture with
`audio_timing` at trace, so `audio_timing.py` reads each phase's own.

What moving the streams from the interrupt to DMA gives the render, on the stream bench's steady phase (3 interleaved
rounds each, both 24-bit streams running from the probe host):

| Song | Streams | USB irq | Voice blocks | Stolen | Culled | Overruns |
|---|---|---:|---:|---:|---:|---:|
| Glitchy_2 | interrupt | 19.4% | 17,163 | 139 | 151 | 10.7 |
| Glitchy_2 | DMA | 0.0% | 25,821 | 105 | 128 | 2.7 |
| Cordae | interrupt | 19.3% | 22,464 | 1 | 8.3 | 0.7 |
| Cordae | DMA | 0.0% | 27,113 | 1 | 7.3 | 0 |

The rings in SDRAM (the `usb-rings-sdram` feature) do no better than in SRAM. The queue to the host is as deep as the
codec's three blocks: a render late enough to empty it has left the codec short as well.

Build a stream-bench image (bench_image.py builds it at the trace floor):

    python3 tools/bench_image.py --define DELUGE_DSP_BENCH=OFF \
        --define DELUGE_STREAM_BENCH_SONG_A=SONGS/problem_songs/Cordae/Cordae.XML \
        --define DELUGE_STREAM_BENCH_SONG_B=SONGS/Glitchy_2.XML \
        --out X.elf

Run it with `stream_bench_matrix.py` as above, then read the captures:

    tools/audio_timing.py report DIR/*/stream-*.events.jsonl

`tools/audio_timing.py overhead --small A --large B --phase steady` fits the per-render fixed cost and the cost per
frame from captures at two render sizes. The drive renders one size, so it needs captures from images whose drive
renders another.

The stream bench's `STREAM-BENCH-RENDER` event also counts the voices the CPU cull took (`culled_voices`) and the
highest direness reached (`direness_max`) per phase.

## 5. The DSP bench's case lists

A DSP bench image times one case list (`DELUGE_DSP_BENCH_CASES`). A whole list fits one capture: the probe drains
the stream's RTT buffer as the bench runs, and the `sample_lanes` list's 468 results came back in one run with nothing
dropped. A run that does lose events reports the drop, and `dsp_bench.py` refuses a capture whose `BENCH-DONE` count
differs from the results it holds. Build it with `tools/bench_image.py --out IMAGE.elf --define DELUGE_DSP_BENCH=ON --define
DELUGE_DSP_BENCH_CASES=<list>`, run it with `tools/dsp_bench.py --elf IMAGE.elf --select IP=<host> --out DIR`, and
afterwards `./dbt configure -DDELUGE_DSP_BENCH=OFF -DDELUGE_STREAM_BENCH=OFF`, since the image build leaves the bench
option cached.

The `fm` list times the q31 4-op FM engine's block (`engines::FMEngine::render`, then the modulator levels stored as the
voice stores them) over a held note, one case per mix of its kernel paths: `fm_carriers` (the NEON sine, held) and
`fm_carriers_ramp` (with the amplitude ramp), `fm_mod1` and `fm_mod2_ramp` (modulators into the NEON FM),
`fm_mod_chain` (modulator 1 into modulator 0, whose loop is scalar), `fm_carrier_fb` and `fm_all_fb` (the scalar
feedback loops), and `fm_unison4_stereo` and `fm_unison4_all_fb_stereo` (four unison parts panned into stereo),
beside the calibration loop and the two `delay_feedback_chain` controls. Cycles are per voice-sample, all unison parts
included.

The `float_filters` list times the float kernels (`fp::OnePole`, `fp::Smoother`, `fp::Svf`) in `Mono`, `Poly` at 2 and
4 lanes, `Linked` at 2 lanes, and an SVF `Bank` of four bands, beside the calibration loop and the two
`delay_feedback_chain` controls. On the device each case sets flush-to-zero at setup and keeps it for the run; on the
host it is held one block at a time. Cycles are per channel-sample for Poly and Linked and per input sample for the
Bank. The figures are in
`docs/dev/a9_dsp_performance.md`.

The `float_voice` list times the float oscillators (BLEP and table saws), the envelope and a whole voice (oscillator,
SVF, envelope amplifier) in `Mono`, `Poly` at 2 and 4 lanes and `Linked` at 2 lanes, with the same controls and the same
flush-to-zero rule. The transition-heavy envelope and voice cases get gate events at the start of each block, inside the
timed region; the `sustain` cases are gated on once at setup and timed with no event. The image prints one extra line
before the cases, `BENCH-INFO build_saw_bands_cycles`: the cycles of the one build of the 90 KB saw-band set, caches
cold. The list also times `fp::Ladder` in both flavours as a processor over the filters' input, and a ladder voice in
which every lane's `fp::Drift` reconfigures its whole chain at the start of each block, inside the timed region. The
figures are in `docs/dev/a9_dsp_performance.md`.

The `wfm` list times the Wavetable FM stage (`audio::pool::WfmStage::render_block`) for six recipes: `additive` (six
operators heard, no cells, 1×), `stack` (a chain into operator 6), `fb2` (a two-operator loop and a chain of four),
`fb_all` (all six in a loop), `posfb` (position feedback on two wavetable operators) and `posmod` (four sines moving
two wavetable carriers' positions); each under the split schedule at 1, 2 and 4 parts (`_split_N`) and under the
single loop at 4 (`_single_4`), beside the calibration loop and the two `delay_feedback_chain` controls. The wavetable
operators read a 64-frame table whose samples are a hash (no table builder linked). `--define DELUGE_WFM_CHUNK=<n>`
builds the stage with another chunk length (`WfmStage::kChunk`). Cycles are per voice-sample.

The `float_warp` list times one warped oscillator (`fp::warp::Osc`) over four voices against today's table saw: with no
slots at 1x and at 2x with its half-band decimator, each of seven warp modes and two slots stacked at 2x, phase
modulation on one voice, SUPER (seven copies at 1×, a pulse, three copies, one voice, and beside PM and fold at
2×), and the engine's decimator and the 47-tap FIR alone, over four voices and one. Cycles are per voice-sample at the output rate. The image prints two
extra lines before the cases, `BENCH-INFO build_saw_bands_cycles` and `BENCH-INFO build_tri_bands_cycles`. The figures
are in `docs/dev/a9_dsp_performance.md`.

The `float_wavetable` list holds the table saw and the two controls; before them the image prints the float
wavetable build's times as `BENCH-INFO` lines (plain and rotating at 256 frames, rotating at 8, plain at 300) and three
of its parts (the 256-frame map, 256 transforms each way at 2048 points). The wavetable reads are timed in the engine:
the `float_warp` list's `fp_warp_wt_*` (`Shape::WAVETABLE`) and `fp_warp_wt2d_*` (`Shape::WAVETABLE_2D`, at 45° and
90°) cases, and SCAN on each (`fp_warp_wt_scan_poly4`, `fp_warp_wt2d_scan_poly4`), over tables the build makes
from the list's synthetic source. T0's layout probe that the list first held is retired; its figures stay in
`docs/dev/a9_dsp_performance.md`, "Float wavetable".

The `float_pool` list times the float voice slice's BLEP voice through `audio::pool::VoicePool`: held at 1, 2, 3, 4, 5
and 8 parts (one bank shape each; 3 parks a lane, 5 and 8 check that a sound costs the sum of its banks), and churning
between Poly2 and Poly4 (a part started, faded and retired every three blocks, two lanes moved at two of the three
edges), against the slice's held voice in Mono and Poly4. The pool writes every part's block values inside the timed
region. Steady cases are per voice-sample, the churn case per pool-sample.

The `float_pool_warp` list times the warp voice (a saw with FM phase from a triangle and a fold, through the same SVF
and amplifier) through the pool at 1, 2 and 4 parts, and at 4 parts at 1x with its warps kept (CPU pressure), and two
SUPER sounds (seven copies alone at 1x, and beside FM phase at 2x) at 1, 2 and 4 parts; per voice-sample. Its
`fp_pool_warp_wt*` cases put osc 1 on a wavetable shape (each class at its costliest recipe: the flat and 2D shapes with
a dry blend and SCAN, the 2D shape with SUPER alone and with SUPER beside a blended warp), each at 1, 2 and 4 parts; the
list no longer fits one image whole, and runs as `DELUGE_DSP_BENCH_ONLY=fp_pool_warp_wt` and
`DELUGE_DSP_BENCH_SKIP=fp_pool_warp_wt`. It is its own list so its image does not also carry the BLEP pool. The image
prints the two band builds' `BENCH-INFO` lines first, as `float_warp` does. The figures, and the cost tables they give
(`audio::pool::kWarpVoiceCosts`, `kWarpSuperVoiceCosts`, `kWarpSuperWarpedVoiceCosts`, and the four wavetable tables),
are in `docs/dev/a9_dsp_performance.md`.

The `float_pool_stages` list times the warp row's voice through the pool with the tone stages (`WarpToneChain`: the
warp source, `ShaperStage`, `FilterAmpStage`): the PLAIN sound at 1, 2 and 4 parts on today's chain (`fp_pool_warp_N`,
`WarpVoiceChain`) and on the tone chain at None and SvfAmp (`fp_tone_plain_N`), the LPG followed and struck
(`fp_tone_follow_N`, `fp_tone_strike_N`) and each shaper kind on SvfAmp (`fp_tone_<kind>_N`), per voice-sample. The first
two show what the tone chain costs when unused; the rest less `fp_tone_plain_N` are the deltas `audio::pool::tone_costs`
books. Each shaper case runs its kind in the layout `kShaperSampleLaned` chose for its width (today sample lanes at 1 and
2 parts, voice lanes at 4), so `fp_tone_<kind>_N` less `fp_tone_plain_N`, times N, is that width's entry in the chosen
layout's table: `kToneShaperSampleCosts` at 1 and 2 parts, `kToneShaperCosts` (voice lanes) at 4. The other layout's
entries are that figure less the `sample_lanes` list's difference between the layouts at the width (section 5 below),
never a `fp_tone` figure: pasting one into the other table would mix the layouts. The filter/amp deltas go into
`kToneFilterAmpCosts`. The figures are in `docs/dev/a9_dsp_performance.md`, "Pool stages".

The `sample_lanes` list measures the shaper slot's layout breakover: when one part's consecutive samples in the lanes
(sample lanes) beat a part per lane (voice lanes). It times the tone chain on SvfAmp, in `SampleLanesTonePool` (room
for 8 parts), per shaper kind at 1, 2, 3, 4, 5 and 8 parts, with the shaper forced to either layout
(`sl_<warm|cold>_<kind>_<parts>_<voice|sample>`, per voice-sample). A cold case sweeps 256 KiB of SDRAM before each block
(`sweep_cache`: one word read and written per line, twice the 128 KB L2), so its state starts out of both caches, as a
render after other sounds does. `sl_cold_sweep` times the sweep alone, and a cold case's own cost is its raw cycles less
the sweep's. `sl_kernel_<clip|parabolic|fold>_<mono|lanes|poly>` time one kernel per placement, as the TimeLanes spike
did. The 155 cases run whole in one capture, or in batches of one kind and temperature at a time
(`DELUGE_DSP_BENCH_ONLY=sl_warm_fold_` is 13 cases with the calibration; a cold batch is
`DELUGE_DSP_BENCH_ONLY=sl_cold_` with the other kinds' `sl_cold_<kind>_` in `DELUGE_DSP_BENCH_SKIP`, so
`sl_cold_sweep` comes along). `tools/sample_lanes_breakover.py batches` prints each batch's build and run commands (one --out per
batch); `table` and `choice` read the runs and print the table and the cheaper layout per kind and width, which
`audio::pool::kShaperSampleLaned` records.

The `look_ahead` list measures look-ahead's breakover: whether a part alone in a Mono bank renders faster with its
fused tail stepped four samples at a time in closed form (the SvfAmp path's SVF and envelope) than stepped exactly. It
times each SvfAmp voice (`blep`, the slice's BLEP voice; `warp`, `wfm` and `res`, the tone chains with the shaper at
NONE, the resonator a String) in a one-part pool forced to either form (`la_<warm|cold>_<voice>_<exact|ahead>`, per
sample), warm and cold as `sample_lanes` does (`la_cold_sweep` the sweep alone). `la_split_<blep|warp>_<2|3|4>` price a
wider sample-laned tail for a follow-up: that many parts each in its own look-ahead Mono bank, per voice-sample, beside
the Poly2 and Poly4 banks' `fp_pool_blep_N` and `fp_tone_plain_N`. It runs in three batches (`DELUGE_DSP_BENCH_ONLY` of
`la_warm_`, `la_cold_` and `la_split_`); `tools/sample_lanes_breakover.py look-ahead-batches` prints their commands, and
`look-ahead` reads every round's runs and prints the table (each case the mean over the rounds ± half their spread), the
decision per voice (on where the cold ahead mean is cheaper) and the
comment line that goes beside a chain's `audio::pool::kChainLooksAhead` switch.

**The float wavetable load check.** `tools/bench_image.py --out X.elf --no-bench --define DELUGE_WAVETABLE_LOAD_BENCH=ON`
builds an image that, once the card is ready, writes `DELUGE/WTCACHE/BENCH.WAV`, loads it as each float wavetable kind
twice (built and cached, then adopted from the cache) through the audio file manager, and deletes its files; with
`$DELUGE_PROBE_HOST` set, `tools/deluge_jlink.py X.elf --select IP=<probe-host> --until WT-LOAD-DONE --json` collects
its `WT-LOAD` lines (documented in `src/deluge/bench/wavetable_load_bench.h`). `--no-bench` matters: the streaming bench
takes the app loop's bench slot first. Reset the option after (`./dbt configure -DDELUGE_WAVETABLE_LOAD_BENCH=OFF`).

**The memory list and the runtime self-check.** `DELUGE_DSP_BENCH_CASES=memory` times memcpy, memset, memmove and
strcmp per call (a case's cycles are cycles per call) at 16 B to 4 KB: `_a` with both pointers aligned, `_u` with
neither word-aligned nor aligned to each other, and `_r` aligned with every line of the destination loaded into L1
first. The `_r` cases are the ones to compare routines with. A store that misses the A9's L1 does not bring its line
in: it goes out to the L2 and stalls the core. So an `_a` case's time depends on which destination lines earlier code
left in L1, and that changes with the image's layout and the cases before it. One 4 KB memset measured 665 cycles in
one image and 1,779 in another. `_lib_` cases call the routines the image links. memcpy, memset and memmove are the
firmware's own (`src/platform/mem`: the Arm optimized-routines memcpy and memset and a NEON memmove), under either
runtime set and under every name the compilers call (`__aeabi_mem*` included). strcmp comes from the C library.

`DELUGE_RUNTIME_CHECK=ON` reports what the libraries compute (`rtcheck_` keys among the capture's `BENCH-INFO` events,
its `meta.info`):
- rounding (`llround`, `lround`, `lroundf`) and text-to-integer conversion (`strtol`, `strtoll`, `atoi`) over fixed
  inputs;
- float and double `to_chars`/`from_chars` over fixed inputs;
- 2^19-value round-trip sweeps of float, double and integer text;
- every memory and string routine over each alignment and the lengths around each power of two, memcpy, memmove and
  memset under their run-time ABI names (`__aeabi_memcpy`, `__aeabi_memmove`, `__aeabi_memset`, `__aeabi_memclr`) too.

Each sweep and check prints a `_failures` count, which must be 0. `tools/runtime_check_compare.py A.json B.json` compares two
images' captures (one per runtime set). It fails on any `_failures` above 0, on any value that differs, and on any
group only one image prints. It passes differences in the C standard's unspecified out-of-range results. The check
reports about 35 values; its image times one case (`DELUGE_DSP_BENCH_ONLY=strcmp_lib_8`) so the run is the check.

**Filters.** A bench image builds one list (`DELUGE_DSP_BENCH_CASES`), and each list owns its cases as statics, so an
image carries only its own list's code and data. `DELUGE_DSP_BENCH_ONLY` keeps only the cases whose names contain it
and `DELUGE_DSP_BENCH_SKIP` (a comma-separated list) drops those whose names contain any of its entries (the
calibration loop always runs); a case left out is
not built. A list too large for one image runs as two: `float_voice` does not fit whole, and runs as
`DELUGE_DSP_BENCH_ONLY=ladder` and `DELUGE_DSP_BENCH_SKIP=ladder`. `tools/bench_image.py` keeps the filters in the
build cache like the case list, so reset them after (`./dbt configure -DDELUGE_DSP_BENCH_ONLY= -DDELUGE_DSP_BENCH_SKIP=`).
