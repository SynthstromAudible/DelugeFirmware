#pragma once

/// @file
/// @brief An audio clip's sample changing in an undo step: the versions either side of its record, and its name's
///        inverse.

import std.compat;

class Action;
class AudioClip;
class Song;

namespace deluge::edits {

/// @brief Runs @p write (writes to @p clip's sample record) and names @p clip @p name, the writes held by @p step as
///        its undo: the versions either side of its sample record (its follower binds the sample back), and the
///        name's inverse (SetClipName: the name is the clip's structure, which no captured record holds).
void record_sample_writes(Action& step, ::Song& song, ::AudioClip& clip, std::string_view name,
                          const std::function<void()>& write);

} // namespace deluge::edits
