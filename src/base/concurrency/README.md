# deluge.base.concurrency

The task↔audio publishing primitives of `docs/dev/target_architecture.md` §4.2: how the interaction tier hands the
render what it reads, and takes back what the render has let go of. Lock-free, allocation-free on the render's side,
and free of any thread library, so they build for the device and the host alike.

- `spsc_ring.cppm` — `SpscRing<E, N>`: a bounded queue from one producer to one consumer (mechanism 2, the event
  lane).

Built into `deluge_base_modules` (`src/base/CMakeLists.txt`) until the base concerns get their own libraries; specs in
`tests/unit/base/concurrency/`, races in `tests/component/stress/` (the `snapshot-primitive-tsan` gate).
