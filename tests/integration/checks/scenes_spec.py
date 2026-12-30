"""The scenes' specs (tests/integration/ui/scenes) on golden_vt_render, one file per process.

The scenario lists its entry table (SCENES_SPEC=--list), which must name exactly the spec files under
tests/integration/ui/scenes, selftest/ aside: the table is generated from the files, so a mismatch means a stale build.
Each file then runs in its own process on its card (tests/integration/checks/scenes_spec_cards.txt; the fixture card
otherwise) and passes only on exit 0 and its entry's markers and result line (SCENES-SPEC-RESULT failures=0), so a crash
or a file that never reaches its result line fails by name, as does one still running after RUN_TIMEOUT_S. The gate
fails when no spec file ran at all. The runner's self-specs pin that a passing file and the card checks pass and that a
failing, a crashing and an empty one (no examples) do not. Every file runs in a fresh process, so no file's leftover
state (a stack song in currentSong, a guard it left open) can reach another.

Gate ui-scenes-spec:
    the scenes' specs (tests/integration/ui/scenes) run on golden_vt_render, one file per process from the app's own
    init, each on its card (tests/integration/checks/scenes_spec_cards.txt, the fixture card otherwise). The scenario's
    entry table must list exactly the spec files under tests/integration/ui/scenes (selftest/ aside), and every file
    must exit 0 and print its own SCENES-SPEC-RESULT failures=0, so a crash, a file that never reaches its result or one
    still running after two minutes fails by name. The runner's self-specs pin a passing file and the card checks
    (SdRoot/NoSdRoot) passing and a failing and a crashing one failing; each file's process is fresh, so one file's
    leftover state cannot reach another. A file that runs no examples fails. The net is temporary: as each scene moves
    onto model addresses and Edits its specs move down to unit specs, and the gate goes when the directory is empty.

Gate app-asan-ui-scenes-spec:
    the ui-scenes-spec gate's checks, on a host app built with AddressSanitizer and UBSan and the allocator's heap
    poisoning: any use-after-free, overflow or undefined behaviour the scenario reaches is fatal (a sound plays its
    record's state, so a record freed under it would read freed memory)
"""

from pathlib import Path

from scenario_gate import after

FIXTURE_CARD = "tests/fixtures/card"
# A spec runs synchronously inside the app's init, where golden_vt_render's own deadlines cannot fire, so a hung file
# is ended here (exit 124) and reported by name. Every file takes well under a second.
RUN_TIMEOUT_S = 120
# The runner's own self-specs, run below with their expected verdicts: built and listed, never run as specs.
NOT_RUN = ("selftest/",)


def _cards(root: Path) -> dict[str, str]:
    cards = {}
    for line in (
        (root / "tests/integration/checks/scenes_spec_cards.txt")
        .read_text()
        .splitlines()
    ):
        line = line.strip()
        if line and not line.startswith("#"):
            spec_id, card = line.split()
            cards[spec_id] = card
    return cards


def _spec_files(root: Path) -> set[str]:
    base = root / "tests/integration/ui/scenes"
    return {
        p.relative_to(base).with_suffix("").as_posix()
        for p in base.rglob("*_spec.cpp")
        if not p.relative_to(base).as_posix().startswith(NOT_RUN)
    }


def _listed(gate) -> list[str] | None:
    run = gate.run(env={"SCENES_SPEC": "--list"}, timeout=RUN_TIMEOUT_S)
    if run.code != 0:
        gate.fail(f"--list exited {run.code}")
        gate.show(run)
        return None
    return [after(line, "SCENES-SPEC-ID ") for line in run.starting("SCENES-SPEC-ID ")]


def _passes(gate, run) -> bool:
    return run.code == 0 and gate.shortfall(run.lines) is None


def _run_spec(gate, spec_id: str, cards: dict[str, str]):
    return gate.run(
        env={
            "SCENES_SPEC": spec_id,
            "SCENES_SPEC_CARD": cards.get(spec_id, FIXTURE_CARD),
        },
        timeout=RUN_TIMEOUT_S,
    )


def _report(gate, spec_id: str, run) -> None:
    seen = (
        "its result line"
        if run.has_line(gate.entry.result)
        else "no passing result line"
    )
    gate.fail(f"{spec_id}: exit {run.code}, {seen}")
    for line in run.lines[-30:]:
        gate.say(f"    {line}")
    for line in run.err.splitlines()[-10:]:
        gate.say(f"    {line}")


# The spec that tests the site table itself: its sites and drops are made on purpose, so the inventory leaves it out
SITE_TABLE_SPEC = "hold_sites_spec"


def _hold_sites(root: Path, spec_id: str, lines, totals: dict, dropped: dict) -> None:
    """Adds a file's HOLD-SITE lines (scenes_spec_scenario.cpp) to @p totals, (site, at) -> [count, spec ids], and its
    HOLD-SITE-DROPPED count, when not zero, to @p dropped."""
    if spec_id == SITE_TABLE_SPEC:
        return
    for line in lines:
        if line.startswith("HOLD-SITE-DROPPED "):
            fields = dict(
                word.split("=", 1) for word in line.split()[2:] if "=" in word
            )
            if int(fields.get("n", "0")) != 0:
                dropped[spec_id] = int(fields["n"])
            continue
        if not line.startswith("HOLD-SITE "):
            continue
        fields = dict(word.split("=", 1) for word in line.split()[2:] if "=" in word)
        at = fields.get("at", "-")
        if at != "-":
            path, _, number = at.rpartition(":")
            resolved = Path(path)
            if resolved.is_absolute():
                try:
                    path = resolved.relative_to(root).as_posix()
                except ValueError:
                    pass
            while path.startswith(("./", "../")):
                path = path.split("/", 1)[1]
            at = f"{path}:{number}"
        total = totals.setdefault((fields.get("site", "?"), at), [0, set()])
        total[0] += int(fields.get("count", "0"))
        total[1].add(spec_id)


def run(gate) -> None:
    cards = _cards(gate.root)
    listed = _listed(gate)
    if listed is None:
        return
    files = _spec_files(gate.root)
    in_table = {spec_id for spec_id in listed if not spec_id.startswith(NOT_RUN)}
    for spec_id in sorted(files - in_table):
        gate.fail(
            f"{spec_id}: a spec file the entry table does not list (stale build?)"
        )
    for spec_id in sorted(in_table - files):
        gate.fail(f"{spec_id}: listed by the entry table but no such file")
    for spec_id in sorted(set(cards) - files):
        gate.fail(
            f"{spec_id}: scenes_spec_cards.txt names a card for a file that does not exist"
        )

    if not in_table & files:
        gate.fail(
            "no scenes spec file ran: the entry table and tests/integration/ui/scenes share none"
        )
    passed = 0
    hold_sites: dict = {}
    hold_drops: dict = {}
    for spec_id in sorted(in_table & files):
        run = _run_spec(gate, spec_id, cards)
        _hold_sites(gate.root, spec_id, run.lines, hold_sites, hold_drops)
        # The lane and record writes the file made outside the one recorded path: they fail it
        # (scenes_spec_scenario.cpp)
        for line in run.lines:
            if (
                line.startswith(("LANE-WRITE-AUDIT", "RECORD-WRITE-AUDIT"))
                and not line.endswith("unscoped=0")
            ) or line.startswith(("LANE-WRITE-SITE", "RECORD-WRITE-SITE")):
                gate.say(f"    {line}")
        if _passes(gate, run):
            passed += 1
        else:
            _report(gate, spec_id, run)
    gate.say(f"{passed}/{len(in_table & files)} scenes spec files passed")
    # Each hold of the render the files made, under its site, over all files: informational, it fails nothing
    for (site, at), (count, spec_files) in sorted(
        hold_sites.items(), key=lambda item: (-item[1][0], item[0])
    ):
        gate.say(
            f"HOLD-SITE-TOTAL site={site} at={at} count={count} files={len(spec_files)}"
        )
    # The holds no site had room for: the totals above leave them out, so their count is said beside them
    gate.say(
        f"HOLD-SITE-DROPPED-TOTAL n={sum(hold_drops.values())} files={len(hold_drops)}"
    )
    for spec_id, n in sorted(hold_drops.items()):
        gate.say(f"HOLD-SITE-DROPPED-AT {spec_id} n={n}")

    for spec_id, should_pass in (
        ("selftest/pass_spec", True),
        # SdRoot/NoSdRoot confirm the installed card, so a card spec cannot silently list the wrong one.
        ("selftest/card_access_spec", True),
        ("selftest/fail_spec", False),
        ("selftest/empty_spec", False),
        ("selftest/crash_spec", False),
    ):
        run = _run_spec(gate, spec_id, cards)
        if _passes(gate, run) != should_pass:
            gate.fail(
                f"{spec_id}: the runner reported it {'passing' if _passes(gate, run) else 'failing'}"
            )
            gate.show(run)
