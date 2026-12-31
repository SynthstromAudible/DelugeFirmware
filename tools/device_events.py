# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The device events the tools read, by name: each is a site whose format starts with its name (or, with `rust`, a
Rust `log` message that does), and the fields a tool reads from it. An event deluge-sdk's emitter writes is the SDK's
to keep. tools/check_device_events.py holds the sources to
this list, so a renamed site or field fails a gate rather than a rig run. A tool that reads a new event or field adds
it here with the site."""

from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True)
class Event:
    """An event: its name, the fields every site of it carries, those some sites carry, whether it is a Rust
    message (whose text has no named fields), whether the decoder names it from what a frame is rather than from a
    format's first word (a contract violation, whatever its message), and whether deluge-sdk's emitter writes it (its
    message is in the SDK, whose tests hold it)."""

    name: str
    required: frozenset[str]
    optional: frozenset[str] = frozenset()
    rust: bool = False
    decoder: bool = False
    sdk: bool = False


def _event(
    name: str,
    required: str = "",
    optional: str = "",
    rust: bool = False,
    decoder: bool = False,
    sdk: bool = False,
) -> Event:
    return Event(
        name,
        frozenset(required.split()),
        frozenset(optional.split()),
        rust,
        decoder,
        sdk,
    )


DECLARED: tuple[Event, ...] = (
    # The DSP bench (src/deluge/bench/app_bench.cpp, fft_cases.cpp), read by tools/dsp_bench.py.
    _event(
        "BENCH", "case n k cycles l1d_refill inst dc_stall issue_empty neon", "lanes"
    ),
    _event("BENCH-INFO", "key value"),
    _event("BENCH-DONE", "cases"),
    _event("BENCH-ERROR", "direction size"),
    _event("BENCH-PARKED", rust=True),
    # The stream bench (src/deluge/bench/stream_bench.cpp), read by tools/stream_bench.py, which keeps every per-phase
    # event's numbers, and tools/audio_timing.py.
    _event("STREAM-BENCH-PHASE-START", "phase"),
    _event(
        "STREAM-BENCH-PHASE",
        "phase ms underrun_wait underrun_unassign depth_mean_x100 depth_max",
    ),
    _event("STREAM-BENCH-HIST", "phase metric unit n mean max"),
    _event("STREAM-BENCH-BUCKET", "phase metric i count"),
    _event(
        "STREAM-BENCH-SCANS",
        "phase resident_calls resident_slots ptr_calls ptr_slots free_calls free_slots evict_calls evict_slots",
    ),
    _event("STREAM-BENCH-CARD", "phase meta_sectors data_calls data_sectors"),
    _event(
        "STREAM-BENCH-FS",
        "phase long_waits_interaction long_waits_storage long_waits_audio max_us_interaction max_us_storage "
        "max_us_audio",
    ),
    _event("STREAM-BENCH-JOB", "phase name max_us runs"),
    _event(
        "STREAM-BENCH-LOADER",
        "phase requests request_ms request_max_ms open_hits open_hit_ms open_misses open_miss_ms reads read_ms "
        "other_ms",
    ),
    _event("STREAM-BENCH-LOADER-CARD", "phase open_card_reads open_card_sectors"),
    _event("STREAM-BENCH-HOLD", "phase longest_ms file line"),
    _event(
        "STREAM-BENCH-RENDER",
        "phase voice_render_kcyc sound_patch_kcyc voice_note_on_kcyc voice_blocks sound_blocks note_ons "
        "culled_voices direness_max stolen_voices players_kcyc",
    ),
    _event(
        "STREAM-BENCH-VOICEKIND",
        "phase osc_cpb sample_cpb fm_cpb ringmod_cpb osc_vf sample_vf fm_vf ringmod_vf note_on_cyc",
    ),
    _event("STREAM-BENCH-LOADPHASE", "phase steps step_ms span_ms"),
    _event(
        "STREAM-BENCH-OUTPUT",
        "phase fires fires_per_s timer_fires fires_idle retries_cv retries_gate retries_din retries_computer "
        "retries_computer_full retries_hosted",
    ),
    _event("STREAM-BENCH-LOADED", "song ok"),
    _event("STREAM-BENCH-BEGIN", "first second"),
    _event("STREAM-BENCH-ARMED", "ms arm_publish_us arm_publishes"),
    _event("STREAM-BENCH-DONE", "failures"),
    # A failure's text is its message; the sites name what failed differently.
    _event("STREAM-BENCH-FAIL", optional="what asked got"),
    _event("STREAM-BENCH-LOADSTEP", "phase ms bound empty in_flight"),
    _event(
        "STREAM-BENCH-WALK",
        "ms demands in_flight_acquire_ms candidates_key_ms collect_ms",
    ),
    _event("STREAM-BENCH-RELEASE", "released ms"),
    _event("STREAM-BENCH-LOADPART", "what ms"),
    _event("STREAM-BENCH-BIND", "acquire_ms set_ms instruction path"),
    _event("STREAM-BENCH-BUILD", "begin_ms bind_ms geometry_ms finish_ms kib path"),
    _event("LOAD-STAGE", "parse_ms"),
    _event("LOAD-BEGIN", "teardown_ms construct_ms read_ms claim_ms"),
    # The boot, settings and memory reports (src/deluge/deluge.cpp, hid/display/oled.cpp, storage/, memory/), read by
    # tools/device_check.py and, for BOOT-MAIN-LOOP, tools/rig_session.py.
    _event("BOOT-MAIN-LOOP"),
    _event("BOOT-FIRST-FRAME"),
    _event("FLASH-SETTINGS", "saved type major minor patch"),
    _event("CARD-SETTINGS", "outcome"),
    _event(
        "MEM",
        "sram sram_free sram_min frunk frunk_free frunk_min sdram_free sdram_min stack stack_hw",
    ),
    _event("STACK", "used free", "at"),
    # The stack guard's collision (src/deluge/memory/stack_guard.cpp), just before its halt; tools/device_check.py
    # fails a run on it.
    _event("COLLISION", "at"),
    # The playhead and automation edits' render holds (src/deluge/playback/move_section.cpp) at each stop, which the
    # device ui-scripts d02 and d04 report: each masked section site's longest hold, the spans that found no room, and
    # the published lanes' bytes. On the host a record operation's or record hold's span also names the source line
    # that opened it (at, line); the device keeps no site, so never prints them.
    _event("PM-SPAN", "site longest_us count", "at line"),
    _event("PM-SPAN-DROPPED", "n"),
    _event("LANES-MEM", "bytes"),
    # The wavetable load bench (src/deluge/bench/wavetable_load_bench.cpp): one WT-LOAD per kind and pass, ok=0 with
    # the error, ok=1 with the table's note, frames and phase times.
    _event("WT-LOAD-BEGIN", "source"),
    _event(
        "WT-LOAD",
        "kind pass ok total_us",
        "error note frames hash_us read_us build_us store_us",
    ),
    _event("WT-LOAD-BOTH", "distinct"),
    _event("WT-LOAD-FAIL", "what"),
    _event("WT-LOAD-DONE", "failures"),
    # A level command's answer, from deluge-sdk's emitter.
    _event("CHANNEL-LEVEL", rust=True, sdk=True),
    _event("EVENTS-DRAIN", required="on"),
    # A contract violation (deluge.base.contract), whatever its message: the device halts after it. Read by
    # tools/deluge_jlink.py's --fail-on-event and the rig checks.
    _event("CONTRACT", decoder=True),
    # The call chain after a violation, a panic or a CPU fault: its PCs, symbolized by deluge-events.
    _event("BACKTRACE", decoder=True),
)

EVENTS: dict[str, Event] = {e.name: e for e in DECLARED}


def fields(event: dict, name: str) -> dict:
    """@p event's fields, once it is the event @p name."""
    if event.get("event") != name:
        raise ValueError(f"expected a {name} event, got {event.get('event')!r}")
    return event.get("fields", {})
