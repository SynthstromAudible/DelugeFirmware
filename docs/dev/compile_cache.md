# Compile cache

Every CMake tree that builds the app (the device build, the host trees and the test trees) compiles through a compiler
cache that `cmake/compile_cache.cmake` sets up. `DELUGE_COMPILE_CACHE` chooses which:

| Mode | Where | What it shares |
|---|---|---|
| `ccache` (default) | CI and anywhere | One checkout's rebuilds. ccache caches no module unit, and a hit needs the checkout at the same path, so worktrees share little. |
| `sccache` | local, opt-in | Worktrees of one commit share every object, module units included. |
| `off` | anywhere | Nothing. |

Set as a cache entry (`-DDELUGE_COMPILE_CACHE=…`), the mode is the tree's own choice. Left empty, the default, the
environment variable of the same name chooses it at each configure, else ccache.

[Robin](robin.md), the other way to build, has a cache of its own that worktrees share.

## The local sccache mode

A second worktree of a commit another worktree has built takes nearly all of its objects from the cache. Measured on
two fresh worktrees of one commit, the first filling an empty cache:

| Build | Second worktree's hits | Cold | Warm |
|---|---|---|---|
| device Debug | 1,304 / 1,304 | 119 s | 34 s |
| device RelWithDebInfo | 1,304 / 1,304 | 165 s | 58 s |
| test trees (unit, unit-arm, ui-scenes-spec, dsp-ubsan, snapshot-primitive-tsan) | 5,323 / 5,328 | 523 s | 90 s |

What remains of a warm build is Rust, linking and the uncached module scans. A cache hit gives the same object a compile
would: the release image of the warm worktree matches the cold one's in every loaded section but the build-id.

### Setting it up

`scripts/build/setup_compile_cache.sh` does all of the below and is safe to run again (`--configure` also reconfigures
the checkout's device build and its host and test trees). By hand:

1. Install sccache (0.19 or newer), so that `sccache` is on the PATH.
2. Build the CMake this mode needs, once: `scripts/build/build_cmake_bmi.sh`. It builds CMake v4.5.1 with
   `scripts/build/cmake-bmi-name-relative.patch` into `~/.local/opt/cmake-deluge-bmi` (or the prefix you give it); its
   version reads `4.5.1-deluge-bmi`. Stock CMake names a module unit's compiled interface by a hash of its absolute
   path, so no other checkout could share an importer's object.
3. `export DELUGE_COMPILE_CACHE=sccache` in your shell. `./dbt` then configures with that CMake (from
   `DELUGE_CMAKE_BMI`, `~/.local/opt/cmake-deluge-bmi` by default). An existing tree keeps the CMake that configured
   it, even when a build re-runs its configure: configure it again with the patched CMake (`cmake -S <source> -B
   <tree>`; `setup_compile_cache.sh --configure` does each of the checkout's trees), or delete it.

sccache's own settings apply: `SCCACHE_DIR` and `SCCACHE_CACHE_SIZE` choose where the cache lives and how big it grows.
The launcher sets `SCCACHE_CLIENT_SIDE=1` unless you set it: sccache's server cannot cache a compile that reads a
response file, and every module importer reads one (CMake's module map).

A tool that configures a tree of its own with stock CMake (the include check's never-built trees) still configures in
this shell: asked for by the environment, the mode warns and takes ccache where its CMake or sccache is missing. Chosen
with `-D`, it refuses to configure instead.

### How it works

- The mode sets CMake's global rule launcher to `scripts/build/relpath_launcher.py`, the one setting that reaches
  CMake's own `std` module targets. It rewrites each compile command so that it is the same in every checkout: an
  absolute path under the checkout becomes relative to the build directory (the toolchain's stays absolute, the same
  in every worktree), `__FILE__`'s prefix map is re-rooted, `-ffile-compilation-dir=.` is added, and clang gets
  `-fmodule-file-home-is-cwd` (through `CCC_OVERRIDE_OPTIONS`, since sccache refuses an `-Xclang` flag it does not
  know) so a module file records its sources relative to the build directory too. A module scan runs as CMake wrote
  it, uncached. `compile_commands.json` keeps CMake's own commands, so clangd and the lint tools see what they always
  have.
- No compile definition names a checkout or build directory: a test's paths come from the tree's generated
  `test_paths.cpp` (`tests/support/test_paths.h`), and `scripts/check_flag_paths.py` refuses a path-valued definition.
  Unity batches name their sources by their path below the checkout root. Both hold in every mode.

The image is the same with and without the launcher in everything but layout: ThinLTO names a promoted local after its
module's source path, which the launcher makes relative, and the global merge orders by those names. Moving a ccache
checkout to another path changes the image the same way, as much; with the launcher, two checkouts' images match.

### Retiring it

The patched CMake goes once a CMake release names module files by their relative path,
and the launcher once CMake and sccache can make a compile command independent of the checkout themselves.
