# deluge.base.containers

Containers the standard library lacks, for code on every layer: free of the device heaps (each takes its allocator as
a parameter) and of any platform header, so they build for the device and the host alike.

- `block_pool.cppm` — `BlockPool`: fixed-size blocks carved from chunks its owner adds and removes with the render held
  off; the render takes and gives blocks in bounded time, on-chip chunks first. The host's memory service keeps one per
  block size for per-voice state.
- `fixed_vector.cppm` — `FixedVector<T, N>`: up to N elements inline, nothing allocated; the part of C++26's
  `std::inplace_vector` its users need, for code that runs without the heap (the shell, the scenes, the harness).
- `segmented_vector.cppm` — `SegmentedVector<T, N, Alloc>`: a growable vector in fixed segments whose elements never
  move, for state one thread grows while another holds references into it.

Rules:
- Imports the contract and the standard library only (`scripts/layers.toml`, row `base-containers`); every library
  may import it.
- Namespace `deluge::base::containers`, spelled out at each use.
- No allocation in `FixedVector` or `BlockPool` (its chunks are the owner's). A full vector is a result (`try_push_back` returns null); a bad index or an empty
  pop is a precondition.

Built into `deluge_base_containers` (`src/base/CMakeLists.txt`); specs in `tests/unit/base/containers/`.
