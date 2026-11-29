#pragma once

/// @file
/// @brief What the preset loads ask of the song and the view beneath: whether an instrument is on an output list, and
///        whether the root view shows a clip's audition pads.

class Instrument;
class Output;

namespace deluge::gui {

/// @return Whether @p instrument is on the output list that starts at @p list.
[[nodiscard]] bool isOnOutputList(const Instrument* instrument, const Output* list);

/// @return Whether the root view shows a clip's audition pads, which a load redraws and the browser leaves the clip's.
[[nodiscard]] bool rootShowsAuditionPads();

} // namespace deluge::gui
