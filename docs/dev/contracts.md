# Contracts: checks, halts and audits

`deluge.base.contract` (`src/base/contract.cppm`) is how the firmware states what must be true. A violated contract
halts the device: there is no resume. It reports where it stopped through the event stream and on the panel, then
stops the core.

## Which call

| Call | When |
|---|---|
| `contract::expects(cond)` | A precondition: what a caller must pass. The site names the file and line; no message. |
| `contract::ensures(cond)` | A postcondition, likewise. |
| `contract::check(cond, "E380 voice {} gone"_f, id)` | Any other invariant, with a message. Its first word is the E-code when it has one. |
| `contract::fail("unknown chain kind {}"_f, kind)` | A state that must not be reached (`[[noreturn]]`). |
| `contract::audit(cond)`, `audit(cond, "…"_f, …)` | A check too costly for a shipping image: compiled only where audits are on. |

`using namespace deluge::site::literals;` brings in `_f`. A message's arguments travel as binary in the event, not as
text, and the decoder renders them. A check that only alpha and beta images make stays inside
`if constexpr (ALPHA_OR_BETA_VERSION)`.

**Audits.** `DELUGE_CONTRACT_AUDIT` is on in host and test builds and Debug images, and off in RelWithDebInfo and
Release (`-DDELUGE_CONTRACT_AUDIT_DEVICE=ON` turns it on there). `audit` is a function, so with audits off its
condition and arguments are still evaluated, and they compile away only when they have no effect. A condition that
calls out of line, shifts by a variable (the compiler then assumes the shift is in range) or reads in a hot loop goes
under the switch too:

```cpp
if constexpr (deluge::contract::kAudit) {
	deluge::contract::audit(scratch.size() >= std::size_t{1} << twiddles.magnitude);
}
```

Check a change with `tools/compare_codegen.py` against the image before it: a DSP kernel's code must not move.

## What a halt does on the device

1. The violation's event, `CONTRACT <message>`, goes into the event stream, then a `BACKTRACE` event: the call chain,
   unwound through the image's unwind tables (every function has one: the device builds with `-funwind-tables`).
2. Interrupts are masked, for good: nothing renders audio or draws behind the report. The halt hook then fades the
   audio out, draws the pad report (yellow for a violation; a Rust panic and a CPU fault have their own colours) and
   puts the halt screen on the OLED:

   ```
   Halted: site 000005f0
   Build 1a2b3c4d
   Tier: ui
   Note both, reboot.
   ```

   The tier is the one the violation ran on (ui, storage or audio). A Rust panic's first line reads
   `Halted: Rust panic`: its message is in the stream, and it has no site record.
3. The core stops. Heartbeats stop with it; a probe can still read the RTT ring.

A violation raised while halting (inside the hook) halts at once, so the first report is the one that stays. A Rust
panic and a UBSan report halt through the same hook; a CPU fault fades the audio and draws its own pad report from the
fault vector.

**Decoding a halt from the screen.** The build id finds the ELF (`--elf-dir` or `$DELUGE_ELF_ARCHIVE`, see
[device_benchmarking.md](device_benchmarking.md)), and the site id, hex as the screen shows it (`0x` optional), finds
the check:

```
tools/deluge-events --site 5f0 --elf <the image's ELF>
0x5f0 contract contract error sysex.cpp:97 SYSEX-HALT requested
```

With a capture, `deluge-events` prints the event and the backtrace symbolized. `device_check.py` counts a `CONTRACT`
event as an error and stops the capture there. Sysex Debug subcommand 5 (`F0 00 21 7B 01 03 05 F7`) makes an alpha or
beta image halt on request, to watch the whole path on a rig.

In a backtrace, a frame inside `violated<…>` may name another check's message: the linker folds identical cold bodies,
so the symbol is whichever survived. The `CONTRACT` event's site names the real check.

## On the host

A violation prints its message and the call chain and aborts. Inside an `ExpectViolation` scope it throws
`contract::Violation{site, text}` instead, which is how a spec tests a check (`to_violate_contract` in
`tests/support/matchers/contract_matchers.h`):

```cpp
to_violate_contract(expect(calling([&] { pool.render(0); })), "precondition");
```

A violation inside a `noexcept` function still terminates: the throw cannot leave it.
