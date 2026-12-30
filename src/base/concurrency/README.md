# deluge.base.concurrency

The task↔audio sharing primitives of `docs/dev/target_architecture.md` §4.2: how the interaction tier hands the
render what it reads, and takes back what the render has let go of. Lock-free, allocation-free on the render's side,
and free of any thread library, so they build for the device and the host alike.

- `snapshot_domain.cppm` — `SnapshotDomain`: the render's block epoch, advanced once per block; what proves the
  render can no longer read a retired object (its stamp plus two).
- `retire_list.cppm` — `RetireList`: deferred destruction against that epoch; `reserve` then `retire_reserved` for a
  retire that cannot fail.
- `publication.cppm` — `Publication<T, Retire, Delete>`: mechanism 1, the publication slot. The current value the render
  reads, a staged successor the render takes at its own moment, and the value a take displaced, parked for the
  interaction tier to retire; every replaced value retired through a `retire_policy` into room reserved first.
- `spsc_ring.cppm` — `SpscRing<E, N>`: a bounded queue from one producer to one consumer (mechanism 2, the event
  lane).
- `observation.cppm` — `Observation<T>`: mechanism 4, a newest-wins triple buffer the render reports sampled state up
  through for display (an engine's live drawing values); a publish the reader has not taken is replaced, never queued.

Built into `deluge_base_concurrency` (`src/base/CMakeLists.txt`; row `base-concurrency` in `scripts/layers.toml`:
the contract and the standard library); specs in `tests/unit/base/concurrency/`, races in `tests/component/stress/`
(the `snapshot-primitive-tsan` gate).
