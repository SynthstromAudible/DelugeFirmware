# deluge_host_memory

The host's render-tier memory: what the render takes and gives back without calling the firmware's heaps, kept by the
interaction tier.

- `platform.h` — `host::Platform`: what this memory needs from the firmware (its heaps by placement, a heap over a
  region, the render-excluding section and a wake for the host's memory job). The firmware implements it once; the
  specs implement it over the C++ heap (`tests/support/memory/test_platform.h`).
- `render_arena.h` — `host::RenderArena`: variable-size blocks from lent regions, each its own heap, with a margin
  for every open slot's reserve. The delays' tapes come from one.
- `host_memory.h` — `host::HostMemory`: the plugin memory service (`plugin/memory_service.h`) over a platform. Its
  general tier forwards to the platform's heaps; its render tier is the tape arena's reservations and the block pools
  (`base/containers/block_pool`), one per size and alignment, which a voice's live pitch shifter takes from. Its job,
  `maintain`, lends the arena's regions and tops up and trims the pools.

Rules:
- Include only the plugin types, the plugin contract's memory service, `base/function_ref.h`, the contract and the
  standard library (`scripts/layers.toml`, library `host-memory`).
- Slots and regions change only inside the platform's section, which allocates nothing: room is made before it.
