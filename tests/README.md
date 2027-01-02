# Tests

The firmware's tests, built for the computer you work on rather than the Deluge.

- `unit/`: the unit tests, and the tests built on the firmware itself (`unit/firmware`, `unit/instruments`,
  `unit/parameters`), each with a README of its own.
- `32bit_unit_tests/`: the memory allocator and containers, which assume 32-bit pointers.
- `spec/`: the signal processing specs.
- `cv_gate/`, `oled_handshake/`, `hardware/`: the OLED and CV drivers, against registers which stand in for the chip's.
- `section_reorder/`: reordering the session's sections.

## Running them

`./dbt test` builds the tests in `build/tests` and runs them. `./dbt test -n` only builds them.

- The tests built on the firmware, and the 32-bit ones, build only on Linux, as their sources need 32-bit pointers.
  On macOS they're left out, and CI runs them.
- `-DTESTS_UBSAN=ON` stops a test at the first undefined behaviour it reaches. CI builds the unit, instrument and
  parameter tests so, but not the specs: configure with it and run `ctest -R _spec` to check a change to `src/dsp`.
- **On a computer which isn't x86**, such as an ARM one running the 32-bit tests through QEMU, a spec can fail where
  it passes on x86: `va_part_spec` fails 57 comparisons. The 32-bit build does its floating point maths with x87
  instructions, and QEMU's emulation of them doesn't give exactly an x86 processor's results. Built with SSE2 maths
  instead (`CFLAGS="-msse2 -mfpmath=sse" CXXFLAGS="-msse2 -mfpmath=sse"`), it passes, as it does on x86 in CI.

## clang-tidy in the tests

Check a change to the tests with `./dbt tidy`, as [CONTRIBUTING](/docs/CONTRIBUTING.md#checking-a-change) says.

- **Their settings.** `tests/.clang-tidy` turns off the checks test code can't meet, such as the one CppUTest's
  `TEST()` macros trip, and reads an `int8_t` as a number rather than a character.
- **A pointer which may be null.** clang-tidy doesn't know a failed `CHECK` stops a test. Where a test goes on to use
  what it checked, fail and return instead:

  ```cpp
  if (song == nullptr) {
  	FAIL("the song didn't load");
  	return;
  }
  ```
