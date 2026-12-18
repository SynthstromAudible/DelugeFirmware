#pragma once

/// @file
/// @brief The job every staged save runs on: the song save's sample collection and document, and `DocumentSaver`'s
///        documents. A save's start requests it, and each run asks for the next one it needs: at once when a machine
///        can move again, or at the deadline of the wait it is on.

#include "runtime/app_loop.h"

import std.compat;

namespace deluge::storage::save {

/// @brief The job that runs @ref saveRoutine, set when the jobs are registered. It has no gap and listens for
///        `DELUGE_WAKE_STORAGE`.
extern deluge::runtime::JobId saveJob;

/// @brief Drive each save machine still in flight one step, and ask for the next run while one has more to do at once.
void saveRoutine();

/// @brief Note that the machine being run ends this run waiting: on the channel's `DELUGE_WAKE_STORAGE`, and at the
///        latest at @p deadlineUs (a stall bound's deadline, or a write-from's re-check).
void waitUntil(uint64_t deadlineUs);

/// @return Whether any save, a staged document or the song save, is still running.
[[nodiscard]] bool anySaveInFlight();

} // namespace deluge::storage::save
