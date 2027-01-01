# Audio-path allocation audit (Phase 2 grounding)

Phase 2 of [`allocator_implementation_plan.md`](./allocator_implementation_plan.md) assumes "the only RT
allocations are cluster slots" and lists confirming that as an open question. This is that confirmation —
a trace of every allocator call reachable from the RT render path (`deluge_app_render()` in
`audio_engine.cpp:552`, which the BSP calls per audio block; voice rendering runs inside it). It is **not**
true that cluster slots are the only RT allocation: there are **three distinct RT-allocation families**, and
the restructure must address all three (or the `deluge_alloc_rt` guardrail will trip on the survivors).

## Family 1 — Cluster slot acquisition (the documented target)

`SampleCluster::getCluster(..., CLUSTER_ENQUEUE)` (`sample_cluster.cpp:66`) lazily calls
`Cluster::create()` (`cluster.cpp:40`) → `GeneralMemoryAllocator::allocStealable(sizeof(Cluster) + size)`
(`cluster.cpp:42`), which can trigger a synchronous steal on the render thread. The SD *read* is already
deferred (`loadingQueue.enqueueCluster`); the *slot alloc + steal* is not. RT call sites:

| Site | Context |
|---|---|
| `voice_sample.cpp:202` | first cluster(s) for a starting sample voice |
| `voice_sample.cpp:847` | advancing into the next uncached cluster |
| `sample_low_level_reader.cpp:305, 382` | low-level reader cluster fetch / advance |
| `time_stretcher.cpp:1126` | time-stretch reading ahead into the next cluster |

Plus a **second flavor** the plan's prose underweights — *cache-write* cluster creation:
`SampleCache::setupNewCluster()` (`sample_cache.cpp:141`) → `Cluster::create(Type::SAMPLE_CACHE, ...)`
(`sample_cache.cpp:154`), reached from `voice_sample.cpp:913` while *writing* the repitch/percussion cache
during render. Same `allocStealable` path; same uniform ~32 KB slot. The slab pool must serve both the
read-streaming and cache-write cluster traffic.

## Family 2 — the time stretcher's cache-tail buffer (resolved)

The legacy stretcher allocated its cache-tail buffer (`allocMaxSpeed`) on the render thread and freed it there. Its
rewrite lends one of eight stereo buffers the engine makes at start (`TailBuffers`,
`src/dsp/fixed/timestretch/context.cppm`; decision 2 of `docs/dev/time_stretcher_design.md`), so the render no
longer allocates for it; with all eight lent there is no crossfade.

## Family 3 — ObjectPool miss (Voice / VoiceSample / SampleStretcher)

`ObjectPool::acquire()` (`object_pool.h:99`) allocates via its `fast_allocator` when the pool is empty
(`object_pool.h:101-103`). The pooled types are `Voice`, `VoiceSample`, `SampleStretcher`
(`audio_engine.h:139-141`), solicited during note-on (`AudioEngine::solicitVoiceSample()` etc.), which can
fire from the sequencer *inside* the audio routine. So an empty-pool note-on is an RT SRAM allocation. The
watermark/prefetch idea applies here too: keep the pools topped up off-RT (`repopulate()` already exists,
`object_pool.h:84`) and make an empty-pool `acquire` on the RT thread a graceful voice-cull (an underrun,
not an allocation), mirroring the cluster-miss fallback.

## Family 4 — the effects' deliberate audio-tier heap work

Two effects take heap work on the audio tier on purpose; neither belongs to the families above.

- **The host's tape arena.** A delay that needs a tape (it starts, or its rate needs a larger one) takes it against its
  reservation (`MemoryService::take`, `host::RenderArena::take`): a bounded-time heap allocation from the first region
  the interaction tier lent with room, given back the same way. When a take leaves less than the margin for the largest
  tapes, it wakes the render memory job off the audio tier; the margin check's trial takes and gives back are heap calls
  too, made inside the service's sections (the job's, a reservation's and a release's). A voice's live pitch shifter
  takes a block from the host's shifter pool, a free-list pop, and allocates nothing.
- **`Reverb::clear`** (`src/effects/reverb.cpp:72`, from `AudioEngine`, `audio_engine.cpp:1505`, so the old tail
  does not play when the reverb starts again) zeroes the held model's part of the reverb's buffer through
  `reset_model` (`reverb.cpp:41`): Freeverb's 28,522 words or the plate's 32,768 floats, the 128 KB union
  (`reverb.h:145`). A zero, not an allocation, but 128 KB of stores inside one render.

## Family 5 — a song swap's settings write (resolved)

A song swap at a launch runs on the render. When it kept the tempo playing it wrote the incoming song's settings
record there, and the record's write copied its shared version first: a heap allocation on the render. Since P5-5
plan W5 the swap writes no record: it reads the settings part the arm published (`model/song/settings_publication.h`)
and hands the tempo to its interaction side, which writes the record. A settings part the render takes or promotes
displaces the one before it, which the interaction tier retires (`AudioEngine::RenderRetire`, room reserved before the
batch is staged): the render frees nothing either.

## Track plays at the take (P5-5 plan W6a-ii)

The render's take of a track table, the swap's promote of one and the interaction tier's direct publish (the render
held off) copy each track's and kit row's plays into what the render plays (`model::apply_plays`,
`model/topology/track_plays_render.cpp`, in SRAM): a value copy that allocates nothing, takes no count and waits on
nothing. An entry whose stamp the object last took is skipped, so a take copies only what its pass changed. A kit
row's arp takes its settings half there, and its generated half when the record's changes. The table holds values
only, no record versions: retiring it, on the interaction tier, frees its vectors and nothing else.

## Room for row players (P5-5 plan B-iii-b-ii-b-ii)

The render's take of a row batch rebinds each clip's row players (`players::ClipPlayer::take_rows`) and allocates
nothing: the publish pass that builds a clip's table makes room for a player per row first
(`ClipPlayer::reserve_rows`), and for the instrument's row blocks likewise (`ActiveClipSets::reserve_rows`), with the
render held off. A row the interaction tier makes between tables gets a pending player only where room is left
(`ClipPlayer::claim`); a miss is counted in host builds (`ROW-PLAY-AUDIT room_misses=`) and the row plays from the next
table. A deleted row's expression set is not freed on the render: it waits, linked through itself, in its song's
publishing until the render's current batch is past it (`RowPublishing::reclaim_sets`), and is freed on the
interaction tier.

## Consequences for the Phase 2 plan

- The "slab pool of uniform 32 KB slots" covers **Family 1 only**. Families 2 and 3 need their own
  off-RT pre-reservation strategy; the single tunable "lookahead depth" becomes *three* watermarks
  (cluster slots, voice/sample/stretcher pools, stretch buffers).
- The **`deluge_alloc_rt` guardrail cannot be a hard trap until all three families are hoisted** — until
  then a debug build would FREEZE on the first streamed/time-stretched/voiced note. Sequencing: land it in
  a *counting/logging* mode first (instrument + prove the path), flip to hard-assert only once the render
  path is provably allocation-free.
- **Verification gap on this branch:** Phase 2 is behavioral (voice-culling timing shifts, underrun
  behavior) and the plan mandates golden re-baseline + ARM/QEMU validation + memory-pressure underrun
  stress. None of that exists on `next` (no goldens, no hardware-in-loop here). The audit and the guardrail
  *mechanism* are safe to land; the behavioral restructure (request/enqueue + slab + watermarks) should
  wait for a branch with the golden fixtures + hardware, or it ships blind.

## RT render thread identity (for the guardrail)

`deluge_app_render()` is the precise bracket — voice rendering happens inside it, and the off-RT loader
(`AudioFileManager::loadAnyEnqueuedClusters`, which is *allowed* to allocate) is called separately from
`routine()`/the SD routine, not from within `deluge_app_render()`. So a single flag set around the body of
`deluge_app_render()` cleanly distinguishes "RT render" (no alloc) from the off-RT loader (alloc OK).
The old `audioRoutineLocked` flag was **not** a suitable signal — non-RT code (menus, sample browser,
playback setup) also set it to *prevent re-entry*, so it did not uniquely mean "inside render." Its replacements,
`AudioEngine::AudioTickHold` and `AudioEngine::audioBusy()`, are not either: a hold is taken by non-RT code, and
`audioBusy()` is true while one is alive.
