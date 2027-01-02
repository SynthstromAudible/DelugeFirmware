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
