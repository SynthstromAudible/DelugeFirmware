# Includes

Every C/C++ file in `src/`, `include/` and `tests/` includes exactly what it uses: no include it doesn't use, no symbol
it reaches only through another header. `scripts/check_includes.py` enforces it in pre-commit (each staged file, whole)
and in CI: a pull request checks what its changes reach, or the whole tree when it changes the gate, its rules, include
resolution or a build file; a push, merge queue run or manual run checks the whole tree.

## How a file is judged

clang-tidy's `misc-include-cleaner` (clang-tidy 23.1.4 in CI; locally the clang-tidy installed with the build's compiler,
23 or newer) judges each file under every
build config in `scripts/includes.toml` that builds it: the device build (RelWithDebInfo), the host test build, and
the host simulator app (the legacy tree with `DELUGE_HOST`). A source is judged where a config compiles it (a
unity-built one through the unity source that includes it); a header where it compiles standalone, with the flags of the
nearest source that includes it, so a config that builds none of its includers does not judge it. A config that
builds an includer but cannot compile the header standalone cannot say what the header uses there, so nothing is
removed from that header. A header nothing
includes takes its library's flags. C files, and headers only C sources include, are judged as C; `c_headers` lists the
headers that are C whoever includes them (the libdeluge ABI).

- An include is **unused** only when every judging config finds it unused, so one used under any `#if` branch stays.
- A **missing** include is one any judging config needs. The fixer inserts it only when it resolves under every config
  that builds the file or an includer; otherwise include it under the guard that needs it, or keep it with a pragma.

The two host configs are trees of their own, `build/includes-host` and `build/includes-host-app`, configured by the
driver, which regenerates whatever a changed CMake file left stale on every run (so a dependency bump, CppSpec's say,
reaches the headers they judge against) and configures them afresh when the command or environment changes. No target
of theirs is built, only the modules the judged files import.

clangd shows the same diagnostics, but sees only the device build: where it calls an include unused that the host build
needs, the gate is right.

## CppSpec comes last

CppSpec's macros (`context`, `subject`, `it`, `expect` and the rest) rewrite any header parsed after them that uses
those names, so a spec includes CppSpec after everything else. `last` in `scripts/includes.toml` names CppSpec; every
header of ours that includes it is a last header too. A file's includes go in three tiers, each a block of its own
(clang-format sorts within a block, never across one):

1. every other include;
2. the bodies: last headers that also bring headers of ours, which must be parsed before any CppSpec macro exists;
3. CppSpec and the last headers that bring only it (`support/spec_main.h`, the matchers).

The gate reports a file whose includes break the order, and `--fix` moves them. A source that includes another source
(a twin spec, which compiles its original under other defines) is not judged; its original is.

## Fixing a finding

    scripts/check_includes.py --fix path/to/file.cpp

edits the file and formats it with the clang-format hook. A removal the file does not compile without (include-cleaner
misses an enumerator of an opaquely declared enum, a conversion to a forward-declared base, a type named through a
template's alias) stays, marked keep with the compiler's error as its reason. Swap such a keep for the header that
defines the type, with a plain reason, when the kept one only passes it along. The check compiles each file against the
tree as it stands, so a file broken by another file's removal (it relied on an include a header it uses just lost) is
caught by the check run after --fix, and gets the defining header by hand. `--fix` with no files fixes the whole tree;
`--fix --no-remove` only inserts, and still reports the removals it leaves.

## Pragmas

Two, each with a reason after it:

- `// IWYU pragma: keep — <reason>`: an include that works by side effect, or a false positive.
- `// IWYU pragma: export — <reason>`: only in a facade listed in `scripts/includes.toml`, which says why the facade
  exists. Anywhere else, include the header where it is used.

## Scope, exclusions and the ignore list

`scripts/includes.toml` names the trees, the paths left out (each with its reason), the facades, and the `[[ignore]]`
headers the engine must never insert or remove (a vendor's or the sysroot's private header): include the public header
by hand. `.clangd`'s `IgnoreHeader` mirrors the ignore list.

A source no build config compiles, or a header that compiles standalone under none, is a finding: build it, make it
stand alone, or exclude it with a reason. A file the build generates into the tree (the l10n strings) is excluded: its
generator writes its includes.

## Merging a branch

After merging `next`, an include block that conflicts resolves by taking either side and running
`scripts/check_includes.py --fix` on the conflicted files.
