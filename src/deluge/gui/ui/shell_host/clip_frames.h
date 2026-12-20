#pragma once

/// @file
/// @brief A clip's transition frame: what the view the clip opens in shows, drawn into `PadLEDs`' transition store for
///        the session's and the arranger's animations into and out of it.
///
/// The callers (`session_root.cpp`, for the automation view, and `arranger_root.cpp`) keep the animation's set-up (its
/// origins, the audio clip's waveform collapse, the timers) and take the store's contents and the time window from
/// here, so neither names the destination's view. Each destination's body is its own file, which that destination's
/// root re-points.

#include "project/clip_address.h"

import std.compat;

namespace deluge::ui::shell {
class Shell;
} // namespace deluge::ui::shell

namespace deluge::gui::shell_host {

/// @brief The view a clip opens in.
enum class ClipDestination : uint8_t { INSTRUMENT_CLIP, KEYBOARD, AUTOMATION, AUDIO_CLIP };

/// @brief Which transition the frame is for, which fixes the store rows it fills: `EXPLODE` (store rows 1..8 the
///        main pads, 0 and 9 the off-screen rows), `EXPAND` (as `EXPLODE` with the sidebar; the keyboard's visible
///        rows from store row 0), `COLLAPSE` (the current view's pads and sidebar as it shows them), `IMPLODE` (the
///        current image and the off-screen rows).
///
/// `EXPLODE` and `IMPLODE` are the grid's and the arranger's animations, `EXPAND` and `COLLAPSE` the session rows'.
enum class FrameUse : uint8_t { EXPLODE, EXPAND, COLLAPSE, IMPLODE };

/// @brief The ticks the destination's first and past-the-last columns begin at.
struct ClipTimeWindow {
	int32_t start = 0;
	int32_t end = 0;
	bool operator==(const ClipTimeWindow&) const = default;
};

/// @brief What a frame function drew.
struct ClipFrame {
	ClipDestination destination = ClipDestination::INSTRUMENT_CLIP;
	ClipTimeWindow window{};
	bool pads_drawn = true; ///< false for an audio clip: its waveform animation draws itself
	bool operator==(const ClipFrame&) const = default;
};

/// @brief The view @p clip opens in (the keyboard first, then the automation view, then its own).
///
/// A clip the song lacks answers `INSTRUMENT_CLIP`; `clip_transition_frame` draws nothing for one.
[[nodiscard]] ClipDestination clip_destination(project::ClipAddress clip);
/// @brief @p clip's destination drawn into the transition store for @p use; none for a clip the song lacks.
///
/// The frame is the song's current clip's, which the transition has made @p clip before it asks: a clip the song has
/// but not current answers none too.
[[nodiscard]] std::optional<ClipFrame> clip_transition_frame(project::ClipAddress clip, FrameUse use);

/// One body per destination, each in its own file, which that destination's lane re-points at its root.
///
/// @pre @p clip is the song's current clip: the legacy views these bodies draw through draw the current clip.
/// @{
[[nodiscard]] ClipFrame instrument_clip_frame(project::ClipAddress clip, FrameUse use); // instrument_clip_frame.cpp
[[nodiscard]] ClipFrame keyboard_frame(project::ClipAddress clip, FrameUse use);        // keyboard_frame.cpp
[[nodiscard]] ClipFrame automation_frame(project::ClipAddress clip, FrameUse use);      // automation_frame.cpp
[[nodiscard]] ClipFrame audio_clip_frame(project::ClipAddress clip, FrameUse use);      // audio_clip_frame.cpp
/// @}

/// @brief An implode's start, the same for every destination: the image on the LEDs, with its occupancy, into store
///        rows 1..8.
void copy_image_into_store();

/// @brief The clip navigation's window, as every destination's body answers it: the first and past-the-last columns'
///        ticks at the clip's scroll and zoom, in triplets when they are on.
[[nodiscard]] ClipTimeWindow clip_time_window();

/// @return Whether the shell is playing a clip transition (or the fade after it): the pad driver's transition arms
///         stand aside while it does, though the UI holds their modes.
[[nodiscard]] bool shell_transition_running();

/// @brief Before @p shell ticks at @p now_ms: let go of a clip transition the UI has left, so it neither plays on nor
///        lands, and hand the host the arrival of one with no fade that the tick ends, so the tick draws its view.
void shell_transition_before_tick(deluge::ui::shell::Shell& shell, uint32_t now_ms);

/// @brief After the shell's tick: hand the host a clip transition's arrival and landing, which change the root UI and
///        so never run beneath the tick.
void shell_transition_after_tick();

} // namespace deluge::gui::shell_host
