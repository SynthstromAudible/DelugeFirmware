"""The emulator backend: play flows on a firmware image in delugemu (~/GitHub/delugemu, or DELUGEMU_ROOT).

Runs are deterministic. The emulator runs paused under an instruction-counted clock (-icount sleep=off), and the
backend advances it to exact virtual times: boot is the first virtual instant the panel is lit and then unchanged for
BOOT_QUIET_MS, a flow's times are virtual milliseconds after it, and every input lands on its millisecond. A snapshot
samples the panel every SAMPLE_MS from its time until the next step (at most WINDOW_MS) and keeps every distinct panel
the window showed, so a blinking LED shows as both its states, not its phase at one instant. A PIC pad flash lasts
6 ms, too short for the samples to see reliably, so delugemu also logs every flash and each panel carries the
(x, y, colour) flashes since the one before, and the pads are the firmware's pad image without the flashes on top.
The panel also carries the pad refresh time and dimmer interval (the pad-brightness setting) the firmware gave the
PIC. Against a delugemu without these readouts, flashes and PIC settings read as empty and the pads are sampled as
shown. Every panel of a window carries the DIN MIDI the image sent since the previous window.

Each flow runs once per card its `# card:` header names (tools/ui_flows/cards.py): a directory or card manifest is
imaged with delugemu's mksd.sh into the run's work directory, a FAT image used as it stands.
"""

from __future__ import annotations

import concurrent.futures
import contextlib
import hashlib
import json
import os
import select
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

from ui_flows import cards, snapshot
from ui_flows.flow import (
    ENCODER_ROLES,
    MIDI_STATUS,
    button_table,
    check_steps,
    midi_bytes,
    parse_script,
)

DELUGEMU = Path(os.environ.get("DELUGEMU_ROOT") or Path.home() / "GitHub/delugemu")
# A run's card images, emulator artifacts and logs, beside its leg directories.
WORK = ".work"

MS = 1_000_000
# 2^2 ns of virtual time per instruction: 250 MIPS, near the Deluge's 400 MHz Cortex-A9.
ICOUNT_SHIFT = 2
# One encoder phase step every 3 ms (a detent in 12 ms): a brisk hand turn. delugemu's default, 50 us, is a turn no
# hand makes, faster than the Rust BSP's decoder samples the B pin (every 1 ms).
ENCODER_PHASE_NS = 3_000_000
BOOT_STEP_MS = 100
BOOT_QUIET_MS = 1500
BOOT_TIMEOUT_MS = 60_000
SAMPLE_MS = 25
# Long enough for a scrolling name's whole cycle; a script leaves that long before its next step where text scrolls.
WINDOW_MS = 8000
# `load NAME`: Load, the browser's listing, one key per character, then Select.
LOAD_OPEN_MS = 1500
LOAD_KEY_MS = 150
LOAD_SETTLE_MS = 800
# What one side's run raises when it fails (a fault, the emulator, the script): reported as that side's `run` row,
# so the other scripts and sides still run.
RUN_FAILURES = (AssertionError, RuntimeError, OSError, KeyError, ValueError, TypeError)


def monitor_errors() -> tuple[type[BaseException], ...]:
    """What a session raises for a readout it lacks: delugemu's QMP error, when delugemu is on the path (a rig
    session has no monitor)."""
    try:
        from delugemu.qmp import QmpError
    except ImportError:
        return ()
    return (QmpError,)


def take_flashes(dz) -> list[list[int]]:
    """The [x, y, colour] pad flashes since the last call (delugemu clears its log on each read); none from a
    delugemu without the readout."""
    try:
        return [list(f) for f in dz.read_pad_flashes()]
    except (AttributeError, *monitor_errors()):
        return []


def pic_settings(dz) -> dict:
    """The refresh time and dimmer interval the firmware last gave the PIC; empty from a delugemu without them."""
    try:
        got = dz.read_pic_settings()
    except (AttributeError, *monitor_errors()):
        return {}
    return {k: got[k] for k in ("refresh_time", "dimmer_interval")}


def pads(dz) -> list:
    """The pads without the PIC's flashes on top, which `take_flashes` reports instead; as shown, flashes and all,
    from a delugemu without that readout."""
    try:
        return dz.read_pads(flashes=False)
    except (TypeError, *monitor_errors()):
        return dz.read_pads()


def panel(dz, random_pads=()) -> dict:
    """What the panel shows now, plus the pad flashes since the previous sample. A pad in `random_pads` reads lit or
    unlit only: its colour is a random row colour, which a flow cannot pin down."""
    shown = pads(dz)
    for x, y in random_pads:
        shown[x][y] = [1, 1, 1] if any(shown[x][y]) else [0, 0, 0]
    return {
        "oled": dz.read_oled(),
        "pads": shown,
        "leds": dz.read_leds(),
        "gold": dz.read_gold_knob(),
        "flashes": take_flashes(dz),
        "pic": pic_settings(dz),
    }


def lit(p: dict) -> bool:
    return any(any(row) for row in p["oled"]) or any(
        any(any(v) for v in col) for col in p["pads"]
    )


def key(p: dict) -> str:
    return json.dumps(p, sort_keys=True)


def boot(dz) -> int:
    """The virtual time (ns) at which the OLED is lit and the pads, LEDs and knob rings have been unchanged for
    BOOT_QUIET_MS. The OLED itself may never settle: a long preset name scrolls for as long as it shows."""
    t = 0
    last, since = None, 0
    while t < BOOT_TIMEOUT_MS * MS:
        t += BOOT_STEP_MS * MS
        dz.run_until(t)
        now = panel(dz)
        still = key({k: v for k, v in now.items() if k not in ("oled", "flashes")})
        if still != last:
            last, since = still, t
        elif (
            any(any(row) for row in now["oled"])
            and lit(now)
            and t - since >= BOOT_QUIET_MS * MS
        ):
            return t
    raise RuntimeError("the panel never settled after boot")


def load(dz, at: int, name: str, buttons) -> int:
    """Open the browser with Load, type `name` on the pad keyboard (a prefix jumps to the entry), and press Select.
    Returns the virtual time the gesture ends."""
    from delugemu import qwerty

    x, y = buttons["Load"]
    dz.button(x, y, True)
    dz.run_until(at + 20 * MS)
    dz.button(x, y, False)
    t = at + LOAD_OPEN_MS * MS
    for ch in name:
        (px, py), shifted = qwerty.key_for(ch)
        if shifted:
            raise ValueError(
                f"`load`: {ch!r} needs shift, which the harness does not type"
            )
        dz.run_until(t)
        dz.pad_event(px, py, True)
        dz.run_until(t + 40 * MS)
        dz.pad_event(px, py, False)
        t += LOAD_KEY_MS * MS
    t += LOAD_SETTLE_MS * MS
    dz.run_until(t)
    x, y = buttons["SelectEnc"]
    dz.button(x, y, True)
    dz.run_until(t + 20 * MS)
    dz.button(x, y, False)
    return t + 20 * MS


def drain(sock: socket.socket) -> bytes:
    """Everything waiting on the non-blocking `sock`."""
    got = b""
    while True:
        try:
            got += sock.recv(4096)
        except BlockingIOError:
            return got


class DinListener:
    """The DIN MIDI bytes an emulator sends to the non-blocking `sock`, received on a thread as they arrive. delugemu
    sends each byte as a datagram of its own, and a socket's receive queue holds a few hundred of those, so a long
    stretch of dense output (clock, MIDI follow's feedback) between two reads would overflow it."""

    def __init__(self, sock: socket.socket):
        self.sock = sock
        # Room for ~10k of those datagrams, so a receiving thread a loaded machine starves loses nothing. The kernel
        # caps it at net.core.rmem_max.
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 8 << 20)
        self.got = bytearray()
        self.lock = threading.Lock()
        self.done = threading.Event()
        self.thread = threading.Thread(target=self._receive, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *exc):
        self.done.set()
        self.thread.join()

    def _receive(self):
        while not self.done.is_set():
            select.select([self.sock], [], [], 0.05)
            with self.lock:
                self.got += drain(self.sock)

    def take(self) -> bytes:
        """Everything received since the previous call. Called with the emulator stopped, so every byte it sent before
        it stopped is here or still in the socket."""
        with self.lock:
            got = bytes(self.got + drain(self.sock))
            self.got.clear()
        return got


def qmp_socket(out: Path) -> str:
    """The QMP socket of the emulator whose artifacts go to `out`. There is one per emulator: they all run in this
    process, and delugemu's default name is per process. The name hashes `out`, which names the card, the script and
    the side, because a Unix socket's path is at most 107 bytes."""
    return f"/tmp/dz_flows_{os.getpid()}_{hashlib.sha256(str(out).encode()).hexdigest()[:16]}.sock"


def free_udp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def launch_emulator(
    elf: Path,
    sd: Path,
    sock: str,
    extra: list[str],
    out: Path,
    env: dict,
    audio: str,
    midi: str,
):
    """delugemu's `DelugeSession.launch`, with SCIF0 (DIN MIDI) on the chardev `midi`: `launch` has no option for it,
    and run.sh's `--midi` puts it on the first serial port, where the firmware's DIN UART is."""
    from delugemu import DelugeSession
    from delugemu.qmp import QmpClient
    from delugemu.session import find_repo_root

    root = find_repo_root()
    Path(sock).unlink(missing_ok=True)
    log = out / "run.log"
    cmd = [
        os.path.join(root, "scripts", "run.sh"),
        str(elf),
        "--sd",
        str(sd),
        "--display",
        "none",
        "--audio",
        audio,
        "--midi",
        midi,
        "--",
        "-qmp",
        f"unix:{sock},server,nowait",
        "-d",
        "int",
        "-D",
        str(out / "int.log"),
        *extra,
    ]
    with open(log, "w") as log_fh:  # the emulator keeps its own copy of the descriptor
        proc = subprocess.Popen(
            cmd,
            cwd=root,
            stdout=log_fh,
            stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL,
            start_new_session=True,
            env=env,
        )
    deadline = time.monotonic() + 90
    while not os.path.exists(sock):
        if proc.poll() is not None or time.monotonic() > deadline:
            proc.kill()
            raise RuntimeError(f"run.sh did not start; see {log}")
        time.sleep(0.1)
    return DelugeSession(
        QmpClient(sock, connect_timeout=15.0),
        proc=proc,
        int_log=str(out / "int.log"),
        repo_root=root,
        artifacts_dir=str(out),
        run_log=str(log),
    )


def run_flow(
    elf: Path,
    sd: Path,
    flash: Path | None,
    script: Path,
    out: Path,
    buttons,
    audio_wav: bool = False,
    session=None,
    din_out: bool = True,
    save_card: Path | None = None,
) -> dict[str, snapshot.Snapshot]:
    """Boot `elf`, play `script`, and return each snapshot: the distinct panels its window showed, first-seen order.

    With `audio_wav`, the codec output goes to out/audio.wav (through delugemu's drift resampler) and, bit-exact as
    the firmware wrote its TX ring, to out/raw.s32 (S32LE stereo); out/times.json holds each snapshot's window in
    virtual ns.
    With `din_out` (delugemu only), every panel of a snapshot's window carries `midi`: the DIN MIDI bytes the image
    sent since the previous window ended, as hex.
    `session(out)`, when given, opens the context the script runs in instead of delugemu (tools/rig_session.py's
    rig device); `elf`, `sd`, `flash` and `audio_wav` then go unused.
    With `save_card`, the image runs on a copy of `sd` made there and its writes stay in it, so what a script saved can
    be read back."""
    out.mkdir(parents=True, exist_ok=True)
    # -snapshot: both images run on one card image; their writes go to a temporary overlay, not the image.
    extra = [
        "-icount",
        f"shift={ICOUNT_SHIFT},sleep=off",
        "-S",
        "-snapshot",
        "-global",
        f"rza1l-gpio.edge-spacing-ns={ENCODER_PHASE_NS}",
    ]
    if save_card is not None:
        save_card.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(sd, save_card)
        sd = save_card
        extra.remove("-snapshot")
    if flash is not None:
        run_flash = out / "flash.bin"
        shutil.copyfile(flash, run_flash)
        extra += ["-global", f"rza1l-spibsc.flash-file={run_flash}"]
    sock = qmp_socket(out)
    steps = parse_script(script)
    check_steps(script, steps)
    snaps = {}
    random_pads: set[tuple[int, int]] = set()
    times = {}
    # QEMU keeps its -snapshot overlay in TMPDIR: on disk beside the artifacts, not in a RAM-backed /tmp.
    env = dict(os.environ, TMPDIR=str(out))
    if audio_wav:
        env["DELUGEMU_SSIF_DUMP"] = str(out / "raw.s32")

    # DIN MIDI: the emulator listens on `din_port` and sends what the image transmits to `din`.
    din = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    din.bind(("127.0.0.1", 0))
    din.setblocking(False)
    din_port = free_udp_port()
    compare_din = din_out

    def emulator(out: Path):
        nonlocal din_port
        # The port is free when picked but QEMU binds it later, so another run can take it first: pick again.
        for attempt in range(3):
            try:
                return launch_emulator(
                    elf,
                    sd,
                    sock,
                    extra,
                    out,
                    env,
                    # Nothing through the host's speakers: silence, or a WAV written on the virtual clock.
                    f"wav,path={out / 'audio.wav'}" if audio_wav else "none",
                    f"udp:127.0.0.1:{din.getsockname()[1]}@127.0.0.1:{din_port}",
                )
            except RuntimeError:
                if attempt == 2:
                    raise
                din_port = free_udp_port()

    def send_midi(dz, message: bytes):
        # The rig device takes MIDI over USB (tools/rig_session.py); the emulator over DIN.
        if hasattr(dz, "midi"):
            dz.midi(message.hex(" "))
        else:
            din.sendto(message, ("127.0.0.1", din_port))

    listener = DinListener(din) if compare_din else contextlib.nullcontext()
    with din, listener, (session or emulator)(out) as dz:
        run_until = dz.run_until
        reached = 0

        def run_until_or_record(ns, timeout=120.0):
            nonlocal reached
            # The VM is already there: a stop time in the past would only run it on to the next timer.
            if ns <= reached:
                return None
            reached = ns
            # A VM that never reaches its stop time leaves where it was and how far its clock got, in stall.txt.
            try:
                return run_until(ns, timeout)
            except TimeoutError:
                dz.q.execute("stop")
                (out / "stall.txt").write_text(
                    f"stop at {ns} ns, virtual clock {dz.vclock_ns()} ns\n"
                    + dz.q.hmp("info registers")
                )
                raise

        dz.run_until = run_until_or_record
        t0 = boot(dz)
        if compare_din:
            listener.take()  # boot's output belongs to no snapshot
        for i, (at_ms, cmd, args) in enumerate(steps):
            at = t0 + at_ms * MS
            dz.run_until(at)
            if cmd == "button":
                x, y = buttons[args[0]]
                dz.button(x, y, args[1] == "down")
            elif cmd == "pad":
                dz.pad_event(int(args[0]), int(args[1]), args[2] == "down")
            elif cmd == "midi" or cmd in MIDI_STATUS:
                send_midi(dz, midi_bytes(cmd, args))
            elif cmd == "random_colour":
                random_pads.add((int(args[0]), int(args[1])))
            elif cmd == "encoder":
                dz.encoder(ENCODER_ROLES.index(args[0]), int(args[1]))
            elif cmd == "load":
                end = load(dz, at, " ".join(args), buttons)
                if i + 1 < len(steps) and t0 + steps[i + 1][0] * MS < end:
                    raise ValueError(
                        f"{script.name}: `load` needs until {(end - t0) // MS} ms, before the next step"
                    )
            elif cmd == "snapshot":
                end = (
                    t0 + steps[i + 1][0] * MS
                    if i + 1 < len(steps)
                    else at + WINDOW_MS * MS
                )
                end = min(end, at + WINDOW_MS * MS)
                seen = {}
                take_flashes(dz)  # flashed before the window
                t = at
                while True:
                    p = panel(dz, random_pads)
                    t += SAMPLE_MS * MS
                    if t >= end:
                        # The flashes between the last sample and the window's end belong to the window too.
                        dz.run_until(end)
                        p["flashes"] += take_flashes(dz)
                        seen.setdefault(key(p), p)
                        break
                    seen.setdefault(key(p), p)
                    dz.run_until(t)
                if compare_din:
                    sent = listener.take().hex(" ")
                    for p in seen.values():
                        p["midi"] = sent
                snaps[args[0]] = list(seen.values())
                times[args[0]] = [at, end]
                dz.screenshot(str(out / f"{args[0]}.png"))
            elif cmd == "quit":
                break
        (out / "snapshots.json").write_text(json.dumps(snaps))
        (out / "times.json").write_text(json.dumps(times))
        try:
            dz.assert_no_aborts()
            # The interrupt log grows by every interrupt taken; only a faulting run's is worth keeping.
            (out / "int.log").unlink(missing_ok=True)
        except AssertionError:  # delugemu's AbortDetected
            # The firmware's fault report and log: the RTT up-buffer, in the region below the stacks (0x202EB000 on
            # older images, 0x202EBFC0 since the reserve was trimmed): the whole span covers either.
            dz.q.hmp(f'pmemsave 0x202eb000 20480 "{out / "rtt.bin"}"')
            raise
    names = snapshot.led_names()
    return {name: snapshot.from_emu(panels, names) for name, panels in snaps.items()}


def legs(
    scripts: list[Path], *, first_only: bool = False
) -> tuple[list[tuple[str, Path, list[Path]]], list[Path]]:
    """(label, card, scripts) for each card the scripts run on, in first-seen order, from each script's `# card:`
    header (tools/ui_flows/cards.py), only the first card of each with @first_only; and the scripts with no header,
    which run nowhere. Two cards with one label raise ValueError."""
    grouped: dict[Path, tuple[str, list[Path]]] = {}
    # The images and the artifacts are named by label, so two cards with one label would run on one image.
    paths: dict[str, Path] = {}
    headerless = []
    for script in scripts:
        named = cards.cards(script)
        if not named:
            headerless.append(script)
            continue
        for text in named[:1] if first_only else named:
            path, name = cards.resolve(text), cards.label(text)
            if paths.setdefault(name, path) != path:
                raise ValueError(f"{name}: one label for {paths[name]} and {path}")
            grouped.setdefault(path, (name, []))[1].append(script)
    return [
        (label, path, group) for path, (label, group) in grouped.items()
    ], headerless


def sd_image(card: Path, at: Path, delugemu: Path) -> tuple[Path, bool]:
    """An SD image of `card`, and whether it was made here (to delete after): a FAT image as it stands; a directory,
    or a card manifest built into one first, imaged at `at` by delugemu's mksd.sh."""
    if card.suffix == ".img":
        return card, False
    tree = cards.tree(card, at.with_suffix(".tree"))
    at.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [str(delugemu / "scripts/mksd.sh"), str(tree), str(at)],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    return at, True


def remove_card(sd: Path) -> None:
    """An SD image sd_image made, and the card tree it built the image from."""
    sd.unlink(missing_ok=True)
    shutil.rmtree(sd.with_suffix(".tree"), ignore_errors=True)


def run(
    elf: Path,
    scripts: list[Path],
    out: Path,
    jobs: int,
    *,
    flash: Path | None = None,
    din_out: bool = True,
    audio_wav: bool = False,
    save_card: Path | None = None,
    first_only: bool = False,
    delugemu: Path = DELUGEMU,
) -> int:
    """Every leg of @scripts on @elf in delugemu: each leg's snapshots in @out/<leg>/ (`<flow>@<card label>`), its
    emulator artifacts under @out/.work/<leg>/, every leg's result in @out/results.json; the number of failed legs.
    @flash is the settings flash the image starts from (erased when None). With @audio_wav each leg's audio goes to
    its artifacts (`run_flow`); with @save_card each leg runs on its own copy of its card, kept as
    @save_card/<leg>.img, so what a flow saved can be read back. With @first_only each flow runs on the first card its
    header names alone, as the rig does. A flow with no header is a failed leg `<flow>@nocard`."""
    out = out.resolve()
    elf = elf.resolve()
    work = out / WORK
    sys.path.insert(0, str(delugemu / "pylib"))
    for d in out.iterdir() if out.is_dir() else ():
        if d.is_dir() and not d.name.startswith("."):
            shutil.rmtree(d)
    plan, headerless = legs(scripts, first_only=first_only)
    buttons = button_table()
    images: dict[str, tuple[Path, bool]] = {}
    results: dict[str, dict] = {
        f"{script.stem}@nocard": {"status": "error: no `# card:` header names a card"}
        for script in headerless
    }
    jobs_list: list[tuple[str, Path]] = []

    def one(job: tuple[str, Path]) -> tuple[str, dict]:
        label, script = job
        leg = f"{script.stem}@{label}"
        t0 = time.monotonic()
        try:
            snaps = run_flow(
                elf,
                images[label][0],
                flash,
                script,
                work / leg,
                buttons,
                audio_wav,
                din_out=din_out,
                save_card=save_card / f"{leg}.img" if save_card else None,
            )
        except RUN_FAILURES as e:
            return leg, {"status": f"error: {type(e).__name__}: {e}"}
        for name, snap in snaps.items():
            snapshot.write(out / leg, name, snap)
        return leg, {
            "status": "ok",
            "wall_s": round(time.monotonic() - t0, 2),
            "snapshots": len(snaps),
        }

    try:
        for label, card, group in plan:
            try:
                images[label] = sd_image(
                    card, work / "cards" / f"{label}.img", delugemu
                )
            except (subprocess.CalledProcessError, OSError) as e:
                remove_card(work / "cards" / f"{label}.img")
                for script in group:
                    results[f"{script.stem}@{label}"] = {
                        "status": f"error: card {card} did not image: {e}"
                    }
                continue
            jobs_list += [(label, script) for script in group]
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            results.update(pool.map(one, jobs_list))
    finally:
        for sd, made in images.values():
            if made:
                remove_card(sd)
    out.mkdir(parents=True, exist_ok=True)
    (out / "results.json").write_text(
        json.dumps({"backend": "emu", "legs": results}, indent=1) + "\n"
    )
    for leg, result in sorted(results.items()):
        print(f"{leg} {result['status']}", flush=True)
    return sum(r["status"] != "ok" for r in results.values())
