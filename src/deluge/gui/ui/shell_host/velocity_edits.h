#pragma once

/// @file
/// @brief The host's velocity editor ports: `VelocityFacts` (a row's squares as the note editor reads them),
///        `VelocityEdits` (velocities set, scaled and ramped as `SetNoteVelocities` edits in the hold's `NOTE_EDIT`
///        step) and `NoteHolds` (the knobs, the sound and the undo step around a held pad, and a row's audition).
///
/// Velocities are MIDI velocities (1..127); ticks are the clip's. A relative scale's ratio is rounded exactly through
/// `automation::RelativeScale`, which divides on the FPU; nothing here divides an integer.

#include <cstdint>
#include <optional>
#include <variant>

namespace deluge::ui::scenes::bind {
class NoteHolds;
class VelocityEdits;
class VelocityFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief Several notes of other velocities: no one value to show, only which way a turn moved them.
struct MixedVelocities {
	bool operator==(const MixedVelocities&) const = default;
};

/// @brief What a velocity turn shows: none before it has seen a note, the one velocity its notes share, or mixed.
using ShownVelocity = std::optional<std::variant<uint8_t, MixedVelocities>>;

/// @brief The velocity editor's reads of a row's squares (`shell_host/velocity_edits.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::VelocityFacts& velocity_facts();

/// @brief The velocity editor's sets, scales and ramps, in the hold's `NOTE_EDIT` step
/// (`shell_host/velocity_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::VelocityEdits& velocity_edits();

/// @brief The model and the sound around a clip screen's held pads (`shell_host/velocity_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteHolds& note_holds();

} // namespace deluge::gui::shell_host
