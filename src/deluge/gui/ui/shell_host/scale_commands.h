#pragma once

/// @file
/// @brief SCALE's commands on an instrument clip: the model's Edits with the device hooks they tell. Nothing is shown:
///        the scenes show what each did, and the legacy view's members keep their own display lines.

#include <cstdint>
#include <optional>

class InstrumentClip;
class Song;

namespace deluge::gui::shell_host::scale_commands {

/// @brief The root a default entry takes, the song's key root, kept where the SCALE button's flash reads it.
int32_t default_root();

/// @brief Whether @p clip refuses scale mode (a MIDI clip on the transpose channel under chromatic control).
[[nodiscard]] bool refused(const InstrumentClip& clip);

/// @brief @p clip into scale mode on pad row @p pad_row's pitch, that row kept where it is, or on the default root
///        pinned where it shows: one undo step. The flash of the default root stops.
/// @return The clip's new scroll, not applied: a view animating the entry moves its rows from the old one.
[[nodiscard]] int32_t enter(InstrumentClip& clip, Song& song, std::optional<uint8_t> pad_row);

/// @brief The device hook for an entry, once its scroll is applied.
void entered();

/// @brief @p clip out of scale mode, the root note on screen kept on its row; the device hook told.
/// @return The scroll change applied.
int32_t exit(InstrumentClip& clip, Song& song);

/// @brief Pad row @p y's pitch the song's root, that row kept where it is: one undo step, the device hook told.
void root_from_row(InstrumentClip& clip, Song& song, uint8_t y);

/// @brief The song's scale learned from the notes of the clips in scale mode: one undo step, the device hook told.
void learn(Song& song);

/// @brief SCALE held: the default root taken now and its flash started; the device hook told.
void flash_root();
/// @brief The default root note's flash toggled, its timer armed again: the sidebar shows it while SCALE is held.
void toggle_root_flash();

} // namespace deluge::gui::shell_host::scale_commands
