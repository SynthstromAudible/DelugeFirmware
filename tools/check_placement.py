#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Checks a linked device image's code placement against what must run from on-chip SRAM.

Rules, with roots from tools/placement_roots.toml:
- pre_sdram: no function the boot reaches before it has restarted SDRAM (Board::new) lies in SDRAM, which it cannot
  fetch from until then.
- hot: no function the audio tier, the streaming tier or an interrupt reaches lies in SDRAM, where every fetch
  competes with sample streaming for the one 16-bit bus. Besides direct calls, this walk follows the entries of every
  SRAM vtable whose address a reached function loads: code that builds an object can run its virtuals. And it starts
  from every vtable entry for a method `[hot] dispatch` names: a virtual the render calls on an object handed to it
  (the playback modes' tick), whichever class overrides it and wherever its vtable is.
- vtables: a vtable in SRAM with an entry in SDRAM's code is a finding unless its class is allowed, or the function
  that entry names is (`[vtables] entries`: a virtual no audio-tier code calls, in a class the render does call). The
  walks follow direct branches and lld's long-branch thunks, and the hot walk the vtables hot code loads, so a virtual
  call on an object built elsewhere and handed to a hot root (clips, outputs; the playback modes but for
  `[hot] dispatch`) is invisible to them; this is where such a call shows, for a class whose vtable is in SRAM. It
  checks the entry, not what the entry calls: SDRAM code behind an SRAM entry the render calls through is kept off the
  render by run-time tier guards alone. A placement entry with match = "defined" moves its namespace's vtables to SDRAM
  too, beyond this rule's sight (scripts/layers.toml says which classes may be there).
- isa: no function of a namespace only the ARM libraries define (`[isa] arm`) is linked as Thumb. A Thumb library that
  instantiates one of their inline members (an in-class body, a template) emits a weak copy of its own, and the link
  keeps whichever copy it meets first: a Thumb copy then runs on the render tier, through every vtable and call that
  names it. The rule reads each function symbol's Thumb bit (bit 0 of its st_value, which the ARM ELF ABI sets on
  every Thumb function and which is the bit callers and vtables branch through), not the `$t` mapping symbols, which
  mark ranges rather than functions and need the ranges reassembled. It checks every such function, not only those the
  hot roots reach: the walk cannot see a virtual call, and a vtable's entry is where a taken-over copy is called from.
- frame: no function reserves more stack than `[frame] limit` bytes, counted as the sum of its `sub sp` immediates (an
  upper bound when it adjusts sp more than once). Not a placement rule, but it reads the same disassembly: the program
  stack is 32 KB and the interrupt executors nest on it, so one large frame anywhere overruns it.

With --report-hot it also prints the size of the code the hot roots reach, by namespace.

Findings listed under `[[known]]` (each with its reason) are printed but do not fail the gate; the list only
shrinks: an entry that matches no finding fails it, so a fixed finding's entry is deleted.

Exit status: 0 clean, 1 findings or stale known entries, 2 a configuration error (a root or `until` that matches nothing, a missing tool).
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from bisect import bisect_right
from collections import Counter, deque
from dataclasses import dataclass, field
from pathlib import Path

import tomllib

SDRAM = (0x0C000000, 0x10000000)
THUNK = re.compile(r"^__(?:Thumbv7|ARMv7|Thumbv7PI|ARMV7PI)\w*?LongThunk_(.+)$")
HEADER = re.compile(r"^([0-9a-f]{8}) <(.+)>:$")
ADDRESS = re.compile(r"^\s*([0-9a-f]+):")
BRANCH = re.compile(
    r"^\s*[0-9a-f]+:\s+(?:bl|blx|b|b\.w|b(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)(?:\.w)?)"
    r"\s+0x[0-9a-f]+ <([^>]+)>"
)
# A literal pool word, its raw bytes printed before it (objdump shows them for data even with --no-show-raw-insn).
WORD = re.compile(r"^\s*[0-9a-f]+:\s+(?:[0-9a-f]{2} )*\s*\.word\s+0x([0-9a-f]+)")
MOVW = re.compile(r"^\s*[0-9a-f]+:\s+movw\s+(\w+), #0x([0-9a-f]+)")
MOVT = re.compile(r"^\s*[0-9a-f]+:\s+movt\s+(\w+), #0x([0-9a-f]+)")
DISAMBIGUATOR = re.compile(r"\[[0-9a-f]+\]")
# A C++ module's owner in a demangled name (`Foo@deluge.dsp.core`).
OWNER = re.compile(r"@[\w.]+")
SP_RESERVE = re.compile(r"^sub(?:\.w|w)?\s+sp, (?:sp, )?#(0x[0-9a-f]+|\d+)$")


class ConfigError(Exception):
    """A root pattern or `until` matches nothing, or the configuration is malformed."""


@dataclass
class Function:
    name: str
    address: int
    calls_at: list[tuple[int, str]] = field(default_factory=list)
    constants_at: list[tuple[int, int]] = field(default_factory=list)
    insns_at: list[tuple[int, str]] = field(default_factory=list)

    @property
    def calls(self) -> set[str]:
        return {t for _, t in self.calls_at}

    @property
    def constants(self) -> set[int]:
        return {v for _, v in self.constants_at}


@dataclass
class Violation:
    rule: str
    function: str
    chain: list[str]


def parse_functions(
    text: str, sizes: dict[str, int] | None = None
) -> dict[str, Function]:
    """Every function in @p text (llvm-objdump -d output), with its direct branch targets and its constants, in order.

    With @p sizes (symbol sizes by name), a line past a function's size is not its own: lld's trap fill between
    functions decodes as stray branches."""
    fns: dict[str, Function] = {}
    cur: Function | None = None
    end: int | None = None
    low: dict[str, int] = {}
    for line in text.splitlines():
        if m := HEADER.match(line):
            cur = fns.setdefault(m.group(2), Function(m.group(2), int(m.group(1), 16)))
            size = (sizes or {}).get(cur.name, 0)
            end = cur.address + size if size else None
            low = {}
            continue
        if cur is None or not (a := ADDRESS.match(line)):
            continue
        at = int(a.group(1), 16)
        if end is not None and at >= end:
            continue
        cur.insns_at.append((at, line[a.end() :].strip()))
        if m := BRANCH.match(line):
            target = m.group(1)
            if "+0x" not in target and target != cur.name:
                cur.calls_at.append((at, target))
        elif m := WORD.match(line):
            cur.constants_at.append((at, int(m.group(1), 16)))
        elif m := MOVW.match(line):
            low[m.group(1)] = int(m.group(2), 16)
        elif m := MOVT.match(line):
            reg = m.group(1)
            if reg in low:
                cur.constants_at.append(
                    (at, (int(m.group(2), 16) << 16) | low.pop(reg))
                )
    return fns


def call_graph(fns: dict[str, Function]) -> dict[str, set[str]]:
    """Each function's callees; a long-branch thunk's callee is the function it is named after."""
    graph = {name: set(f.calls) for name, f in fns.items()}
    for name in fns:
        if m := THUNK.match(name):
            graph[name] = {m.group(1)} if m.group(1) in fns else set()
    return graph


def reach(graph: dict[str, set[str]], roots: list[str]) -> dict[str, str | None]:
    """Breadth-first: every function reachable from @p roots, mapped to the caller it was first reached from."""
    parents: dict[str, str | None] = {r: None for r in roots}
    queue = deque(roots)
    while queue:
        node = queue.popleft()
        for callee in sorted(graph.get(node, ())):
            if callee not in parents:
                parents[callee] = node
                queue.append(callee)
    return parents


def path(parents: dict[str, str | None], node: str) -> list[str]:
    chain = [node]
    while parents[chain[-1]] is not None:
        chain.append(parents[chain[-1]])
    return chain[::-1]


def sdram_reached(fns, parents, lo, hi, rule="hot") -> list[Violation]:
    """Every function of the walk @p parents (from reach()) that lies in `[lo, hi)`, apart from lld's thunks, with the
    chain it was reached by."""
    return [
        Violation(rule, name, path(parents, name))
        for name in sorted(parents)
        if name in fns and lo <= fns[name].address < hi and not THUNK.match(name)
    ]


def prefix(
    fn: Function,
    demangled: dict[str, str],
    until: str | None = None,
    until_insn: str | None = None,
) -> tuple[set[str], set[int]]:
    """@p fn's callees and constants before a cut: its first call to a function whose demangled name matches
    @p until, or its first instruction matching @p until_insn (for a step the optimiser inlined)."""
    if (until is None) == (until_insn is None):
        raise ConfigError(
            f"check_placement: {fn.name}'s prefix needs exactly one of until and until_insn"
        )
    if until is not None:
        rx = re.compile(until)
        cut = next(
            (
                at
                for at, t in fn.calls_at
                if rx.search(DISAMBIGUATOR.sub("", demangled.get(t, t)))
            ),
            None,
        )
    else:
        rx = re.compile(until_insn)
        cut = next((at for at, insn in fn.insns_at if rx.search(insn)), None)
    if cut is None:
        raise ConfigError(
            f"check_placement: {fn.name} has no call or instruction matching {until or until_insn!r}"
        )
    return (
        {t for at, t in fn.calls_at if at < cut},
        {v for at, v in fn.constants_at if at < cut},
    )


def frame_bytes(fn: Function) -> int:
    """The stack @p fn reserves: the sum of its `sub sp, #imm` instructions. A dynamic reservation (`sub sp, rN`, an
    alloca) is not counted."""
    return sum(
        int(m.group(1), 0) for _, insn in fn.insns_at if (m := SP_RESERVE.match(insn))
    )


def oversized_frames(fns: dict[str, Function], limit: int) -> list[Violation]:
    return [
        Violation("frame", name, [f"reserves {n} B of stack (limit {limit} B)"])
        for name, fn in sorted(fns.items())
        if (n := frame_bytes(fn)) > limit
    ]


def vtable_hits(
    words_by_vtable: dict[str, list[int]], lo: int, hi: int
) -> dict[str, list[int]]:
    hits = {}
    for cls, words in words_by_vtable.items():
        inside = [w for w in words if lo <= (w & ~1) < hi]
        if inside:
            hits[cls] = inside
    return hits


def thumb_functions(readelf_text: str) -> dict[str, int]:
    """Every function symbol of @p readelf_text (llvm-readelf -sW) whose Thumb bit is set, at its address (bit cleared)."""
    out = {}
    for line in readelf_text.splitlines():
        f = line.split()
        if len(f) == 8 and f[3] == "FUNC":
            value = int(f[1], 16)
            if value & 1:
                out[f[7]] = value & ~1
    return out


def strip_owners(name: str) -> str:
    return OWNER.sub("", name)


def _top_level(name: str):
    """Each character of @p name with whether it sits outside every template argument list and parenthesis."""
    angle = paren = 0
    for i, c in enumerate(name):
        if c == "<":
            angle += 1
        elif c == ">" and angle:
            angle -= 1
        elif c == "(":
            paren += 1
            yield i, c, angle == 0 and paren == 1
            continue
        elif c == ")":
            paren -= 1
        yield i, c, angle == 0 and paren == 0


def qualified_name(name: str) -> str:
    """The qualified name of the function @p name demangles to: its return type and its parameter list dropped (the
    last top-level parenthesised group, and the last top-level space before it)."""
    opens = [i for i, c, top in _top_level(name) if c == "(" and top]
    head = name[: opens[-1]] if opens else name
    spaces = [i for i, c, top in _top_level(head) if c == " " and top]
    return head[spaces[-1] + 1 :] if spaces else head


def isa_findings(
    thumb: dict[str, int], demangled: dict[str, str], arm: list[str]
) -> list[Violation]:
    """The Thumb functions of @p thumb whose qualified name (module owners stripped) matches a pattern of @p arm."""
    rx = [re.compile(a) for a in arm]
    return [
        Violation("isa", name, [f"Thumb at {address:#010x}; its library is ARM"])
        for name, address in sorted(thumb.items())
        if any(
            r.search(qualified_name(strip_owners(demangled.get(name, name))))
            for r in rx
        )
    ]


def vtable_edges(
    fns: dict[str, Function], vtables: list[tuple[int, int, set[str]]]
) -> dict[str, set[str]]:
    """For each function, the entries of every vtable (start, end, entry names) whose range holds one of its constants.

    Code that loads a vtable's address builds an object of that class, so the object's virtuals can run wherever that
    code runs. Any address inside the range counts: a class with several bases has an address point per base."""
    ranges = sorted(vtables, key=lambda r: r[0])
    starts = [r[0] for r in ranges]
    edges: dict[str, set[str]] = {}
    for name, f in fns.items():
        if hit := _ranges_holding(f.constants, ranges, starts):
            edges[name] = set().union(*(ranges[i][2] for i in hit))
    return edges


def vtables_loaded(
    functions: list[Function], vtables: list[tuple[int, int, set[str]]]
) -> int:
    """How many vtables hold a constant of one of @p functions."""
    ranges = sorted(vtables, key=lambda r: r[0])
    starts = [r[0] for r in ranges]
    return len(
        set().union(*(_ranges_holding(f.constants, ranges, starts) for f in functions))
    )


def _ranges_holding(constants: set[int], ranges, starts: list[int]) -> set[int]:
    """The indices into @p ranges (sorted by start, @p starts their starts) of those holding one of @p constants."""
    hit = set()
    for c in constants:
        i = bisect_right(starts, c) - 1
        if i >= 0 and c < ranges[i][1]:
            hit.add(i)
    return hit


def unexcused_hits(
    hits: list[int], names_by_address: dict[int, str], entries: list[re.Pattern]
) -> list[int]:
    """The vtable words of @p hits that name a function no `[vtables] entries` pattern excuses."""
    return [
        w
        for w in hits
        if not any(e.search(names_by_address.get(w & ~1, "")) for e in entries)
    ]


def apply_known(
    findings: list[Violation], known: list[dict], demangled: dict[str, str]
) -> tuple[list[Violation], list[Violation], list[dict]]:
    """Splits @p findings into those no `[[known]]` entry covers and those one does, and returns the entries that cover
    nothing (stale: the finding was fixed, so the entry must go)."""
    used = [False] * len(known)
    remaining, covered = [], []
    for v in findings:
        name = DISAMBIGUATOR.sub("", demangled.get(v.function, v.function))
        hit = next(
            (
                i
                for i, k in enumerate(known)
                if k["rule"] == v.rule and re.search(k["function"], name)
            ),
            None,
        )
        if hit is None:
            remaining.append(v)
        else:
            used[hit] = True
            covered.append(v)
    return remaining, covered, [k for k, u in zip(known, used) if not u]


def dispatch_patterns(config: dict, bench_image: bool) -> list[str]:
    """`[hot] dispatch`: the virtual methods the render calls on objects built elsewhere, unless @p bench_image, which
    links none of the app's classes."""
    return [] if bench_image else list(config["hot"].get("dispatch", []))


def dispatch_roots(
    vtables: list[tuple[int, int, set[str]]], patterns: list[str], names: dict[str, str]
) -> list[str]:
    """Every entry of @p vtables whose name (@p names: demangled, by function) one of @p patterns matches: each
    class's override of a virtual the render calls through a pointer it was handed, which no direct branch or loaded
    vtable leads the walk to. Matched by name, not by class: a method of the same name in an unrelated class only adds
    a root. A pattern matching no entry is a ConfigError."""
    entries = set().union(*(r[2] for r in vtables)) if vtables else set()
    roots = set()
    for pattern in patterns:
        rx = re.compile(pattern)
        hit = {e for e in entries if rx.search(names.get(e, e))}
        if not hit:
            raise ConfigError(f"[hot] dispatch {pattern!r} names no vtable entry")
        roots |= hit
    return sorted(roots, key=lambda e: names.get(e, e))


def hot_patterns(config: dict, bench_image: bool) -> list[str]:
    """The hot rule's root patterns: `[hot] roots`, and `[hot] app_roots` (the app's audio and streaming tiers) unless
    @p bench_image, which starts neither tier."""
    hot = config["hot"]
    return list(hot["roots"]) + ([] if bench_image else list(hot.get("app_roots", [])))


def match_roots(patterns: list[str], demangled: dict[str, str]) -> list[str]:
    """The mangled names whose demangled form (disambiguators stripped) matches any of @p patterns."""
    found = []
    for pattern in patterns:
        rx = re.compile(pattern)
        hit = [m for m, d in demangled.items() if rx.search(DISAMBIGUATOR.sub("", d))]
        if not hit:
            raise ConfigError(
                f"check_placement: root pattern {pattern!r} matches no function"
            )
        found += hit
    return sorted(set(found))


def hot_report(
    names: list[str], sizes: dict[str, int], demangled: dict[str, str]
) -> list[tuple[str, int]]:
    """The reachable code size by library: `deluge::<library>` for namespaced code, else the first name component
    (a legacy class, a Rust crate, a C function)."""
    totals: Counter[str] = Counter()
    for name in names:
        parts = (
            DISAMBIGUATOR.sub("", demangled.get(name, name))
            .split("(")[0]
            .split("<")[0]
            .split("::")
        )
        key = (
            "::".join(parts[:2])
            if parts[0] == "deluge" and len(parts) > 2
            else parts[0]
        )
        totals[key] += sizes.get(name, 0)
    return sorted(totals.items(), key=lambda kv: (-kv[1], kv[0]))


def _run(tool: list[str], stdin: str | None = None) -> str:
    return subprocess.run(
        tool, input=stdin, check=True, capture_output=True, text=True
    ).stdout


def _symbols(nm_text: str) -> dict[str, tuple[int, int]]:
    out = {}
    for line in nm_text.splitlines():
        f = line.split()
        if len(f) == 4:
            out[f[3]] = (int(f[0], 16), int(f[1], 16))
        elif len(f) == 3:
            out[f[2]] = (int(f[0], 16), 0)
    return out


def _data_blobs(objcopy: str, readelf: str, elf: str) -> list[tuple[int, bytes]]:
    """The bytes of the image's `.rodata` and `.data`, and of `.sdram_init` (SDRAM's code and the vtables placed with
    it), each with its address."""
    sections = []
    for line in _run([readelf, "-SW", elf]).splitlines():
        f = line.replace("[ ", "[").split()
        if (
            len(f) > 5
            and f[0].startswith("[")
            and f[1] in (".rodata", ".data", ".sdram_init")
        ):
            sections.append((f[1], int(f[3], 16)))
    blobs = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, addr in sections:
            out = Path(tmp) / name.strip(".")
            _run([objcopy, "-O", "binary", f"--only-section={name}", elf, str(out)])
            blobs.append((addr, out.read_bytes()))
    return blobs


SRAM_START = 0x20000000


def vtable_words(
    blobs: list[tuple[int, bytes]],
    syms: dict[str, tuple[int, int]],
    lo: int = SRAM_START,
) -> dict[str, list[int]]:
    """The words of every vtable linked at or above @p lo (by default, those in SRAM), by its `_ZTV` symbol: two
    classes of one demangled name (an anonymous namespace's in two translation units) keep their own. A vtable of size
    0 has none."""
    words = {}
    for sym, (addr, size) in syms.items():
        if not sym.startswith("_ZTV") or addr < lo or not size:
            continue
        for base, data in blobs:
            if base <= addr < base + len(data):
                raw = data[addr - base : addr - base + size]
                words[sym] = [
                    int.from_bytes(raw[i : i + 4], "little")
                    for i in range(0, len(raw) - 3, 4)
                ]
    return words


def vtable_ranges(
    syms: dict[str, tuple[int, int]],
    words: dict[str, list[int]],
    fns: dict[str, Function],
) -> list[tuple[int, int, set[str]]]:
    """Each vtable's address range, with the functions its words name (the Thumb bit cleared); none for a vtable
    naming no function."""
    at = {f.address: name for name, f in fns.items()}
    ranges = []
    for sym, vtable in words.items():
        addr, size = syms[sym]
        entries = {at[w & ~1] for w in vtable if w & ~1 in at}
        if entries and size:
            ranges.append((addr, addr + size, entries))
    return ranges


def vtable_findings(
    words: dict[str, list[int]],
    demangled: dict[str, str],
    lo: int,
    hi: int,
    allow: list[re.Pattern],
    entries: list[re.Pattern],
    names_by_address: dict[int, str],
) -> list[Violation]:
    """The vtable rule: each SRAM vtable with an entry in SDRAM code `[lo, hi)` that neither its class (by demangled
    name) nor that entry's function is allowed, reported by its class."""
    findings = []
    hits = vtable_hits(words, lo, hi)
    for sym in sorted(hits, key=lambda s: (demangled.get(s, s), s)):
        cls = demangled.get(sym, sym).removeprefix("vtable for ")
        if any(a.search(cls) for a in allow):
            continue
        if left := unexcused_hits(hits[sym], names_by_address, entries):
            findings.append(
                Violation("vtable", cls, [f"{len(left)} entries in SDRAM code"])
            )
    return findings


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    p.add_argument("elf")
    p.add_argument(
        "--roots", default=str(Path(__file__).with_name("placement_roots.toml"))
    )
    p.add_argument("--report-hot", action="store_true")
    p.add_argument(
        "--bench-image",
        action="store_true",
        help="a DSP bench image: it starts no app tier, so [hot] app_roots are not looked for",
    )
    for tool in ("objdump", "nm", "objcopy", "readelf", "cxxfilt"):
        p.add_argument(f"--{tool}", default=f"llvm-{tool}")
    args = p.parse_args(argv)

    sys.path.insert(0, str(Path(__file__).parent))
    import compare_codegen  # its disassemble() also covers the SDRAM-resident code

    try:
        config = tomllib.loads(Path(args.roots).read_text())
        frame_limit = config["frame"]["limit"]
        nm_text = _run([args.nm, "-S", "-n", "--defined-only", args.elf])
        syms = _symbols(nm_text)
        fns = parse_functions(
            compare_codegen.disassemble(args.objdump, args.elf, nm_text),
            {n: size for n, (_, size) in syms.items()},
        )
        names = sorted(set(fns) | {s for s in syms if s.startswith("_ZTV")})
        demangled = dict(
            zip(names, _run([args.cxxfilt], "\n".join(names) + "\n").splitlines())
        )
        fn_names = {n: demangled[n] for n in fns}
        graph = call_graph(fns)
        pre_cfg = config["pre_sdram"]
        pre = match_roots(pre_cfg["roots"], fn_names)
        code_only = match_roots(pre_cfg["code_only"], fn_names)
        hot = match_roots(hot_patterns(config, args.bench_image), fn_names)
        blobs = _data_blobs(args.objcopy, args.readelf, args.elf)
        words = vtable_words(blobs, syms)
        # The virtuals the render calls through a pointer it was handed: every class's override, wherever its vtable is
        hot += dispatch_roots(
            vtable_ranges(syms, vtable_words(blobs, syms, lo=0), fns),
            dispatch_patterns(config, args.bench_image),
            fn_names,
        )
        # A prefix function becomes a pseudo-root whose callees and constants are those before its `until` call.
        prefix_fns: list[str] = []
        for entry in pre_cfg["prefix"]:
            for name in match_roots([entry["function"]], fn_names):
                calls, _ = prefix(
                    fns[name], demangled, entry.get("until"), entry.get("until_insn")
                )
                root = (
                    f"{name} (before {entry.get('until') or entry.get('until_insn')})"
                )
                graph[root] = calls
                pre.append(root)
                prefix_fns.append(name)
    except (
        ConfigError,
        KeyError,
        subprocess.CalledProcessError,
        FileNotFoundError,
    ) as e:
        print(f"check_placement: {e}", file=sys.stderr)
        return 2

    pre_parents = reach(graph, pre + code_only)
    findings = sdram_reached(fns, pre_parents, *SDRAM, rule="pre_sdram")
    # A prefix function's own body runs before SDRAM is restarted too.
    findings += [
        Violation("pre_sdram", n, [n])
        for n in prefix_fns
        if SDRAM[0] <= fns[n].address < SDRAM[1]
    ]
    # Only the hot walk follows virtual calls: nothing before SDRAM restarts builds an object with a vtable.
    vtables = vtable_ranges(syms, words, fns)
    hot_graph = {n: set(c) for n, c in graph.items()}
    for name, extra in vtable_edges(fns, vtables).items():
        hot_graph[name] |= extra
    hot_parents = reach(hot_graph, hot)
    followed = vtables_loaded([fns[n] for n in hot_parents if n in fns], vtables)
    findings += sdram_reached(fns, hot_parents, *SDRAM, rule="hot")

    lo, hi = syms["__sdram_text_start"][0], syms["__sdram_text_end"][0]
    allow = [re.compile(a) for a in config.get("vtables", {}).get("allow", [])]
    entries = [re.compile(e) for e in config.get("vtables", {}).get("entries", [])]
    names_by_address = {fn.address: fn_names[n] for n, fn in fns.items()}
    findings += vtable_findings(
        words, demangled, lo, hi, allow, entries, names_by_address
    )

    findings += oversized_frames(fns, frame_limit)

    thumb = thumb_functions(_run([args.readelf, "-sW", args.elf]))
    unnamed = sorted(set(thumb) - set(demangled))
    demangled.update(
        zip(unnamed, _run([args.cxxfilt], "\n".join(unnamed) + "\n").splitlines())
    )
    isa = isa_findings(thumb, demangled, config.get("isa", {}).get("arm", []))
    for v in isa:
        demangled[v.function] = strip_owners(demangled[v.function])
    findings += isa

    known = config.get("known", [])
    for k in known:
        if not k.get("reason"):
            print(
                f"check_placement: known entry {k.get('function')!r} gives no reason",
                file=sys.stderr,
            )
            return 2
    findings, covered, stale = apply_known(findings, known, demangled)
    for k in stale:
        print(
            f"known: {k['rule']} {k['function']!r} matches no finding any more: delete it from placement_roots.toml"
        )
    for v in covered:
        print(f"known {v.rule}: {demangled.get(v.function, v.function)}")
    for v in findings:
        chain = " -> ".join(demangled.get(n, n) for n in v.chain)
        print(f"{v.rule}: {demangled.get(v.function, v.function)}\n    {chain}")

    hot_set = [n for n in hot_parents if n in fns]
    if args.report_hot:
        sizes = {n: s for n, (_, s) in syms.items()}
        for group, size in hot_report(hot_set, sizes, demangled):
            print(f"{size:9d}  {group}")
    print(
        f"check_placement: {len(findings)} finding(s), {len(covered)} known, {len(stale)} stale known; "
        f"{len(pre_parents)} pre-SDRAM and {len(hot_set)} hot functions walked, {followed} vtables followed"
    )
    return verdict(len(findings), len(stale), args.bench_image)


def verdict(findings: int, stale: int, bench_image: bool) -> int:
    """The exit code: 1 on any finding, or on a stale known entry in a product image (a bench image leaves out the app
    code most known entries name, so there they are expected to match nothing); else 0."""
    return 1 if findings or (stale and not bench_image) else 0


if __name__ == "__main__":
    sys.exit(main())
