#pragma once

// The engine's single render domain: the epoch the audio render advances once at the start of every block. Every
// structure the render reads that another tier replaces or frees -- the retire list's deferred destruction, the model
// retire queue, the publication slots' retired values -- stamps and reclaims against THIS domain. There must never be
// a second one: two epochs would make "two blocks have passed" mean two different things.

#include "processing/engines/audio_engine.h"

import std;
import deluge.base.concurrency.publication;
import deluge.base.concurrency.snapshot_domain;

namespace AudioEngine {
/// @brief The render domain (see above). Defined in audio_engine.cpp.
deluge::base::concurrency::SnapshotDomain& renderDomain();

/// @brief The engine's retire policy for a `Publication` of @p T: each replaced value goes, whole, onto the engine's
///        retire list (retireMemory()), into room reserveRetirements() made, and is deleted two blocks later.
template <class T>
struct RenderRetire {
	[[nodiscard]] static constexpr std::size_t room_for(const T& /*old*/, const T* /*successor*/) noexcept { return 1; }
	static void reserve(std::size_t n) { reserveRetirements(n); }
	static void retire(T* old, const T* /*successor*/) noexcept {
		retireMemoryReserved(old, [](void* object) { delete static_cast<T*>(object); });
	}
};
} // namespace AudioEngine
