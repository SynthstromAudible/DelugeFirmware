# deluge_host_memory

The host's render-tier memory: what the render takes and gives back without calling the firmware's heaps, kept by the
interaction tier.

- `platform.h` — `host::Platform`: what this memory needs from the firmware (its heaps by placement, a heap over a
  region, the render-excluding section and a wake for the host's memory job). The firmware implements it once; the
  specs implement it over the C++ heap (`tests/support/memory/test_platform.h`).
- `render_arena.h` — `host::RenderArena`: variable-size blocks from lent regions, each its own heap, with a margin
  for every open slot's reserve. The delays' tapes come from one.

Rules:
- Include only the plugin types, the plugin contract's memory service, `base/function_ref.h`, the contract and the
  standard library (`scripts/layers.toml`, library `host-memory`).
- Slots and regions change only inside the platform's section, which allocates nothing: room is made before it.
