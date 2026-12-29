#pragma once

/// @file
/// @brief What a write the engine makes now notes into, from the interaction tier's slot (model/edits/recording.h):
///        the writer passes it on to its store's entry.

#include "project/capture_stores.h"
#include "project/recorder.h"

namespace deluge::project {
class Song;
} // namespace deluge::project

namespace deluge::edits {

/// @return What a write made now notes into: the slot's transaction, its shielded stores quieted, under a recorded
///         write; every store quieted outside one while a transaction is open; nothing on the render tier, or where
///         no scope is open.
[[nodiscard]] project::Recorder recorder() noexcept;

/// @return What a write of store @p S to @p model made now notes into (recorder()).
template <project::capture_store S>
[[nodiscard]] S::Noted sink(const project::Song& model) noexcept {
	return recorder().sink<S>(model);
}

} // namespace deluge::edits
