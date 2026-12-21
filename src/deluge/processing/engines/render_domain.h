#pragma once

// The engine's single render domain: the epoch the audio render advances once at the start of every block. Every
// structure the render reads that another tier replaces or frees -- the retire list's deferred destruction, the model
// retire queue, the publication slots' retired values -- stamps and reclaims against THIS domain. There must never be
// a second one: two epochs would make "two blocks have passed" mean two different things.

import deluge.base.concurrency.snapshot_domain;

namespace AudioEngine {
/// @brief The render domain (see above). Defined in audio_engine.cpp.
deluge::base::concurrency::SnapshotDomain& renderDomain();
} // namespace AudioEngine
