#pragma once

/// @file
/// @brief The host's RootViews, built in `shell_host/root_views.cpp`.

#include "project/clip_address.h"
#include <cstdint>
#include <optional>

class Output;

namespace deluge::project {
enum class TrackId : uint32_t;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class AutomationLeaves;
class RootViews;
struct ArrangementPlacement;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's RootViews: each the call the audio clip view's own arm makes to leave the clip or open a menu.
[[nodiscard]] deluge::ui::scenes::bind::RootViews& root_views();

/// @name The legacy clip views' switches to each other, performed now as `root_views()` performs them after a tick
/// @{

/// @brief The instrument clip view's CLIP arm: the automation view as `to_automation(AutomationEntry{})` opens it.
void open_automation_from_clip();

/// @brief The instrument clip view's velocity-editor shortcut at (@p x, @p y) with an audition held: the automation
///        view's `NOTE_VELOCITY` entry; a kit under affect-entire opens folded.
void open_automation_note_velocity(uint8_t x, uint8_t y);

/// @brief Whether (@p x, @p y) is the velocity-editor shortcut, which with an audition held opens the automation
///        view's note editor on velocity.
///        Takes the int32 a saved shortcut is held in, so a value no pad has is no shortcut.
[[nodiscard]] bool velocity_shortcut_at(int32_t x, int32_t y);

/// @brief The automation view's CLIP back to the instrument clip view, as `to_instrument_clip()` opens it.
void open_instrument_clip();

/// @brief The kit's selected drum changed while the automation view is the current UI on its params (or overview)
///        with affect-entire off: its selection goes back to the overview, now, inside the drum change, as the
///        view's own audition and mute pads reset it.
void automation_params_drum_changed();

/// @}

/// @brief The automation view's leaves no `root_views()` request performs as it does, after the tick as they are.
[[nodiscard]] deluge::ui::scenes::bind::AutomationLeaves& automation_leaves();

/// @brief The session the root view (from the performance view).
void sessionAsRoot();

/// @brief Into @p clip's view from the session (`transitionToViewForClip`), or the current clip's with none.
void sessionToClipView(std::optional<deluge::project::ClipAddress> clip);

/// @brief The master compressor's gain-reduction meter on the upper mod LEDs while its knobs are being edited, a
///        fifth of the graphics routines (`potentiallyUpdateCompressorLEDs`): the session's and the views over it.
void updateCompressorLeds();

/// @brief The session's way to the arranger (`goToArrangementEditor`): the clip view's zoom and scroll kept for the way
///        back, the arranger the root.
void sessionToArranger();

/// @brief The session's way to the arranger with @p output's instance just placed (`insert_into_arrangement`) held as
///        the arranger's pressed instance at its column @p x, row @p y, ready to be dragged.
void sessionToArrangerHolding(::Output& output, const deluge::ui::scenes::bind::ArrangementPlacement& placed, uint8_t x,
                              uint8_t y);

/// @name The arranger's switches to the other roots, performed now as `root_views()` performs them after a tick
/// @{

/// @brief The arranger's SESSION arm (`goToSongView`): the clip view's zoom and scroll put back, the session the root.
void arranger_to_session();

/// @brief The arranger's SESSION arm with an instance held, its clip moved to the session (`moveClipToSession`): the
///        session the root, the rows layout holding @p clip by the pad (@p x, @p y) on the row it shows on, its release
///        doing nothing more; the gold knobs on @p clip.
void arranger_to_session_holding(project::ClipAddress clip, uint8_t x, uint8_t y);

/// @brief Into @p clip's view from the arranger's instance at pad (@p x, @p y), which starts at @p instance_start: the
///        clip current, the explode (or an audio clip's expand) begun from that pad.
void arranger_into_clip(project::ClipAddress clip, uint8_t x, uint8_t y, int32_t instance_start);

/// @brief The arranger's CLIP arm: the automation view on the arrangement, as `to_automation({.from =
///        AutomationEntry::From::ARRANGEMENT})` opens it.
void open_automation_from_arranger();

/// @brief A root's KEYBOARD arm: the performance view, opened by KEYBOARD (`performanceViewOpenedByKeyboard`).
void open_performance_from_keyboard();

/// @brief The rename scene on @p track's name, over the view, in the guest (open already, or opened for it); nothing
///        for a track the song does not hold.
void open_track_name_scene(project::TrackId track);

/// @}

/// @brief Open the view or UI a root scene's press asked for during the shell's tick (SESSION, CLIP, SELECT, SAVE,
///        LOAD), now that the tick has drawn and sent its frame: opened inside it, the new root or UI would be drawn
///        over, and a menu opening would empty the input the tick is still reading.
void dispatchRootViewOpens();

/// @brief Drop an open a root scene asked for and the tick has not dispatched: the UIs are taken down for another
///        song, whose clip ids the open's clip would name.
void forgetRootViewOpens();

} // namespace deluge::gui::shell_host
