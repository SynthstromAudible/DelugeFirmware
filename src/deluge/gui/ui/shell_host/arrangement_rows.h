#pragma once

/// @file
/// @brief The host's `ArrangementRows`: the arrangement read from the current song, its tracks by their outputs' ids
///        and their instances as the arranger's render reads them, the extent and the zoom limit from the song's
///        instances.

#include "project/track_kind.h"
#include <cstdint>
#include <string>

class Output;

namespace deluge::project {
enum class TrackId : uint32_t;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class ArrangementRows;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The arrangement's tracks, instances and navigation (`shell_host/arrangement_rows.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::ArrangementRows& arrangement_rows();

/// @brief The output @p track names in the current song, or null.
[[nodiscard]] ::Output* output_for(project::TrackId track);

/// @brief @p output's name as its held row's screen shows it: its own, else a MIDI track's channel (or "Lower",
///        "Upper", "Transpose"), a CV track's ("1 and 2" for both), else empty.
[[nodiscard]] std::string output_display_name(::Output& output);

/// @brief What tells @p output apart from the other tracks of its kind: a MIDI or CV track's channel, an audio
///        track's mode; none for a synth or a kit.
[[nodiscard]] project::TrackKindDetail output_kind_detail(const ::Output& output);

} // namespace deluge::gui::shell_host
