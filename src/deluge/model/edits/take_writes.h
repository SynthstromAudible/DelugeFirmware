#pragma once

/// @file
/// @brief A recording take's writes as transactions: what a take changes in the model (its notes, its length) is
///        written on the interaction tier, in a transaction whose version pairs its pass's step holds as the take's
///        undo.

#include "base/function_ref.h"

import std.compat;

class Action;
class Song;

namespace deluge::edits {

/// @brief [interaction] Runs @p write, a take's writes, in a transaction held by @p step as its undo: the transaction's
///        pairs folded into the step's where they go on from them (FoldRule::Continues), so a write no step holds
///        between two of the take's transactions stays when the take is undone. A row the transaction makes or drops is
///        left to the take: undo keeps a row a take made. With no @p step (an arrangement take, or none to be had), @p
///        write runs as the instrument's own, which no step holds.
void record_take_writes(::Song& song, Action* step, base::function_ref<void()> write);

} // namespace deluge::edits
