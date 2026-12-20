# Debug, trace and counters on the RZ/A1L

What the chip offers for seeing inside a running Deluge: the CoreSight debug and trace blocks, the Cortex-A9's
performance monitor (PMU), and the L2 cache controller's event counters. It covers where each block sits, how to reach
it, what it can and cannot tell you, and how to combine them. For the rig and the bench workflow, see
[device_benchmarking.md](device_benchmarking.md); for what the counters have found, see
[a9_dsp_performance.md](a9_dsp_performance.md).

## The blocks and how they connect

![Debug, trace and counter topology of the RZ/A1L](images/debug_and_trace_topology.svg)

The map comes from walking the CoreSight ROM tables on the rig (`tools/deluge_trace/coresight.py` does the walk).
Addresses are as the CPU sees them. The probe sees the debug blocks at `0x800xxxxx` instead of `0xFC0xxxxx`: the J-Link
DLL reports the funnel at `0x80024000`, the ETF at `0x80021000`, the TPIU at `0x80023000` and the PTM at `0x8003C000`.

| Block | Address | CoreSight part | What it does |
|---|---|---|---|
| ROM table | `0xFC000000` | 0x012 | Root of the walk |
| CTIs | `0xFC002000`, `0xFC008000`, `0xFC00C000` | 0x906 | Cross-trigger interfaces; which block each serves is unconfirmed |
| Renesas ICE registers | `0xFC00F000` | class 0xF | `JTTRCSEL` (`0xFC00F004`) muxes the trace pins |
| 2nd ROM table | `0xFC020000` | 0x4A9 | The trace subsystem's table |
| ETF (TMC) | `0xFC021000` | 0x961 | Trace FIFO between the funnel and the TPIU |
| Trace CTI | `0xFC022000` | 0x906 | Cross-triggers for the trace subsystem |
| TPIU | `0xFC023000` | 0x912 | Drives the trace port pins |
| Funnel | `0xFC024000` | 0x908 | Merges trace sources; the PTM is on port 0 |
| Core debug | `0xFC030000` | 0xC09 | Halt, breakpoints, watchpoints, PC sampling (`DBGPCSR`) |
| PMU | `0xFC031000` | 0x9A0 | Cycle counter and six event counters |
| Core CTI | `0xFC038000` | 0x906 | Cross-triggers for the core: halt, restart, PMU overflow |
| PTM-A9 | `0xFC03C000` | 0x950 | Program flow trace |
| L2C-310 | `0x3FFFF000` | not CoreSight | L2 cache controller, with two event counters |

No ETB turned up in the walk, so the trace port pins are the only way trace leaves the chip.

**Two paths.**

- **Control (debug APB).** Probe → SWD → DAP (SW-DP and APB-AP) → debug APB. Every CoreSight block above can be read
  and written on this path, with the core running or halted, and no code on the core is involved. Any SWD probe can do
  this; a J-Trace is not needed.
- **Trace data (ATB and pins).** PTM → funnel → ETF → TPIU → trace pins → J-Trace. Only the PTM's program-flow packets
  travel here. Nothing else on the chip feeds the funnel that we use.

The PMU and the L2C counters are on neither trace path: their counts are read as registers, never streamed.

**Locks.** Each CoreSight block ignores writes from the debug side until its Lock Access Register (offset `0xFB0`) is
written `0xC5ACCE55`. Reads work while it is locked.

## The PTM: program flow, no events

The PTM-A9 speaks PFT 1.0 (`ETMIDR` `0x411CF301`). It records:

- **Waypoints:** every taken or not-taken branch, as atoms, and the targets of indirect branches.
- **Exceptions and context changes.**
- **Cycle counts, in cycle-accurate mode:** the cycles between consecutive waypoints. `deluge_trace.py` always runs it
  this way (`ETMCR` `0x1000`).

It does not record:

- **Timestamps.** This part has no timestamp generator (`ETMCCER` `0x000008EA`). Time comes only from summing cycle
  counts, so it is lost across a gap in the trace.
- **Data:** no addresses or values of loads and stores. PFT has no data trace.
- **Events:** no cache misses, stalls or PMU events. PFT has no event packets.

**What a miss looks like in a trace.** A miss's stall lengthens the block that contains it. A block that runs well over
its usual count in some iterations probably took a miss there. The trace cannot say which instruction in the block
missed, whether it was the I or the D side, or prove the extra cycles were a miss at all: a full NEON queue looks the
same (see the PTM findings in [a9_dsp_performance.md](a9_dsp_performance.md)).

**Limits.**

- **Granularity:** one branch-to-branch block. The cycles inside a block are not split among its instructions.
- **Bandwidth:** TRACECLK runs at 32.5 MHz on a 4-bit port, about 32 MB/s. Cycle-accurate mode costs about a byte per
  waypoint, so loops tighter than about 12 cycles a branch overflow the port. The decoder resyncs after each overflow,
  and the time in between is lost. Trace a narrower address range to keep up.

## The PMU: exact counts, no locations

The A9's PMU has a cycle counter and six event counters, each able to count any of the A9's events (Cortex-A9 TRM,
DDI 0388, chapter 11). The DSP bench programs five of them (`src/deluge/bench/pmu_a9.h`):

| Counter | Event | Counts |
|---|---|---|
| `L1D_REFILL` | 0x03 | L1 data cache refills: data misses |
| `INSTRUCTIONS` | 0x68 | Instructions leaving the renaming stage (the architectural 0x08 is not implemented) |
| `DC_STALL` | 0x61 | Cycles stalled with a linefill pending: the cost of data misses |
| `ISSUE_EMPTY` | 0x66 | Cycles the issue stage dispatches nothing |
| `NEON` | 0x74 | NEON instructions renamed |

Other events useful for cache work are 0x01 (instruction cache misses) and 0x60 (instruction-side stall cycles). The
bench doesn't count them today.

### Reaching it

- **From code**, through CP15. This is how the bench does it: program the events, start, and read everything after an
  `isb` at the region's edges.
- **From a probe**, through the PMU's memory-mapped registers at `0xFC031000` on the debug APB. This needs no code on
  the core and works while it runs. Unlock the block first. Firmware and probe share one set of counters: whichever
  side programs the events last decides what they count, so don't program them from the probe during a bench run.
- **Not through trace.**

Either way, the event counters count only while non-invasive debug is permitted (the NIDEN and SPNIDEN signals). If
they are not permitted, the counters read zero while the cycle counter still runs, which looks like a misprogrammed
event.

### How precise it is

- **Counts are exact.** These are hardware counters, not samples. Every refill and every stall cycle is counted, and
  the cycle counter ticks every core cycle (the bench doesn't use the ÷64 divider).
- **Regions are exact when bracketed in code.** Reading after an `isb` pins the boundary to an instruction. The read
  sequence adds a few instructions, the same every time, so it subtracts out.
- **Location and timing are not recorded.** A region's counts say how many misses and stall cycles happened in it,
  not where or when.
- **Overflow sampling is imprecise.** Preset a counter to overflow every N events and record the PC in the
  interrupt, and you get a statistical profile of where misses happen. The PC lands some instructions after the one
  that caused the event (skid), and at N = 1 the interrupt per miss changes the cache behaviour being measured.
- **Probe reads of a running core give rates, not regions.** They aren't synchronised with the code. Pair them with
  `DBGPCSR` (PC sampling through the core debug block) for a rough non-intrusive profile.

## The L2C-310: the L2 cache and its counters

The L2 is an Arm L2C-310 (PL310) on the A9's AXI ports. It is a memory-mapped peripheral at `0x3FFFF000`, not a
CoreSight block: it doesn't appear in the ROM tables and isn't on the debug APB. Firmware reaches it as memory; the
probe reaches it as memory too, the same way RTT reads its buffers. The register block is `rza1_hal::pac::L2C`.

### How it is set up

Read on the rig (2026-12-07):

| Register | Offset | Value | Meaning |
|---|---|---|---|
| Cache ID | `0x000` | `0x410000C8` | L2C-310, RTL r3p2 |
| Control | `0x100` | `0x00000001` | L2 enabled |
| Auxiliary control | `0x104` | `0x32020000` | 8 ways of 16 KB (128 KB); instruction and data prefetch on |
| Prefetch control | `0xF60` | `0x34000000` | Instruction and data prefetch on, offset 0 |
| Power control | `0xF80` | `0x00000001` | Standby mode enabled |

Lines are 32 bytes, as in the L1. The A9's `ACTLR` reads `0x00000004` at the same point: L1 D-side prefetch on, the L2
prefetch hint (bit 1) off, write-full-line-of-zeros (bit 3) off.

The prefetch experiments found nothing worth changing: double linefill and the A9's L2 hint move the FIR-lines case by
at most 0.6 %, and a prefetch offset of 7 costs 2 % (see [a9_dsp_performance.md](a9_dsp_performance.md)).

**Maintenance.** The firmware cleans and invalidates L2 lines by physical address (`reg7_clean_inv_pa`, then
`reg7_cache_sync`) when it hands a buffer to DMA through the uncached mirror, for example in
`src/platform/device/src/peripherals/usb_audio.rs`.

### The event counters

The L2C-310 has two event counters of its own. The registers are in the PAC (`reg2_ev_counter_ctrl`,
`reg2_ev_counter{0,1}_cfg`, `reg2_ev_counter{0,1}`, and the interrupt registers beside them), but nothing in the tree
uses them yet.

| Offset | Register |
|---|---|
| `0x200` | Event counter control: enable, reset each counter |
| `0x204` | Counter 1 configuration: event source, overflow interrupt |
| `0x208` | Counter 0 configuration |
| `0x20C` | Counter 1 value |
| `0x210` | Counter 0 value |

The sources, from the L2C-310 TRM (DDI 0246; not in the local Arm document set, and not tried on the rig):

| Source | Counts |
|---|---|
| `CO` | Evictions (castouts) of a line from the L2 |
| `DRREQ`, `DRHIT` | Data reads that reach the L2, and the ones that hit |
| `DWREQ`, `DWHIT` | Data writes that reach the L2, and the ones that hit |
| `DWTREQ` | Data writes with write-through |
| `IRREQ`, `IRHIT` | Instruction reads that reach the L2, and the ones that hit |
| `WA` | Write-allocate allocations |
| `IPFALLOC` | Allocations made by the L2's own prefetcher |
| `EPFRCVD`, `EPFHIT`, `EPFALLOC` | Prefetch hints from the A9, the ones that hit, and the allocations they caused |
| `SRRCVD`, `SRCONF` | Speculative reads received, and the ones confirmed |

Two counters means one question at a time. L2 data misses are `DRREQ − DRHIT`, so counting them takes both counters.
Like the PMU, the counts are exact totals between reads. Because an L1 miss reaches the L2 as a request, `DRREQ` should
roughly match the PMU's `L1D_REFILL` from data reads; the PMU says how many L1 misses there were, the L2 counters say
how many of those went all the way to SDRAM.

**Unchecked:** whether this part gates the L2 counters on the debug-authentication signals as the PMU's are gated. The
L2C-310's Debug Control register (`0xF40`) reports `SPNIDEN`. Read it before trusting a zero.

## Putting them together

| Question | Tool | Precision |
|---|---|---|
| How many L1 data misses, and what they cost | PMU `L1D_REFILL`, `DC_STALL` | Exact counts for a bracketed region |
| How many went on to SDRAM | L2C `DRREQ`, `DRHIT` | Exact counts, two at a time |
| Which blocks and iterations are slow | PTM, cycle-accurate | Exact cycles per branch-to-branch block |
| Where the misses are, roughly | PMU overflow interrupt, or probe `DBGPCSR` sampling | Statistical; skid of a few instructions |

**The recipe for a cache question.** Run the bench's PMU counters on the function to get the count and the stall
cycles. Trace the same function with the PTM to see which blocks carry extra cycles. If the excess in the trace roughly
matches `DC_STALL`, misses explain the slow blocks. If it doesn't, look elsewhere: NEON queue stalls look the same in a
trace. Add the L2 counters when the question is whether misses are served from the L2 or from SDRAM.

## Traps

- **Trace takes the SPI boot flash's pins.** `JTTRCSEL` muxes the trace port onto the pins the boot flash uses. While
  trace is enabled the flash reads all `0xFF`, so a reset boots to an undefined instruction. Enable trace only once the
  app is running, and power-cycle (or restore the pins) before resetting or loading through the probe afterwards.
- **Enable only funnel port 0.** With every port enabled (`FUNCTL` `0x3FF`) the ETF's flush never finishes, the PTM
  can't drain and overflows. `FUNCTL` `0x301` works, and also releases a stuck flush.
- **Unlock before writing.** Writes to a locked CoreSight block are silently ignored. Write `0xC5ACCE55` to its LAR
  first.
- **Counters reading zero.** With non-invasive debug not permitted, the PMU's event counters stay at zero while its
  cycle counter runs.
- **The J-Link DLL reprograms the trace path at start.** At RAWTRACE start it sets the trace mux and reprograms the ETF
  itself. Our TPIU, ETF and PTM settings survive it, but read them back if a capture looks wrong.
- **RAWTRACE returns the buffer reversed.** It comes newest byte first; reverse the whole buffer, not each frame.

## Open questions

- Which blocks the three CTIs at `0xFC002000`, `0xFC008000` and `0xFC00C000` serve.
- How the CTIs are wired to each other, and whether the PMU's overflow reaches the core CTI on this part. Cross-triggers
  could stop a trace or halt the core on a counter overflow, but nothing uses them yet.
- Whether the L2C's event counters need `SPNIDEN`, and whether the probe reaches the L2C without halting the core.
