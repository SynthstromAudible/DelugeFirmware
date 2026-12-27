#pragma once
/// @file
/// @brief The roots' side of the shell's clip transitions, shared by the session's and the arranger's: which view a
///        clip opens in, what that view shows for a transition, and the transition played with the UI held until it
///        arrives in its view and lands.

#include "gui/views/clip_transition_running.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "ui/scenes/services/clip_transition.h"

import std.compat;
import deluge.ui.gfx.grid.clip_transition;

namespace deluge::gui {

/// @brief The view a clip opens in.
enum class ClipView : uint8_t { INSTRUMENT_CLIP, KEYBOARD, AUTOMATION, AUDIO_CLIP };

/// @brief The view @p clip opens in: the keyboard first, then the automation view, then its own; `INSTRUMENT_CLIP`
///        for a clip the song lacks.
[[nodiscard]] ClipView clip_view(project::ClipAddress clip);

/// @brief The kind of root @p view is.
[[nodiscard]] deluge::ports::view::RootKind clip_view_root(ClipView view);

/// @brief Which transition a source is for, which fixes what of the view it takes: `EXPLODE` (the main pads and the
///        rows just off the screen), `EXPAND` (as `EXPLODE` with the sidebar; the keyboard's visible rows from margined
///        row 0), `COLLAPSE` (the view's pads and sidebar as it shows them), `IMPLODE` (the pads shown, with the clip
///        view's rows just off the screen while it is seen).
enum class SourceUse : uint8_t { EXPLODE, EXPAND, COLLAPSE, IMPLODE };

/// @brief What @p view shows of @p clip, the song's current clip, for @p use, as the transition moves it.
///
/// An explode or expand into the automation view sets its next entry to the clip's context first, which is the
/// context it opens in.
[[nodiscard]] deluge::ui::gfx::grid::MarginedImage transition_source(ClipView view, project::ClipAddress clip,
                                                                     SourceUse use);

/// @brief The pads as the shell last drew them, from margined row @p first_row: occupied where lit, but every main pad
///        of the keyboard (@p keyboard), as the keyboard's own frame marks them.
[[nodiscard]] deluge::ui::gfx::grid::MarginedImage shown_pads(uint8_t first_row, bool keyboard);

/// @brief The ticks the clip view's first and past-the-last columns begin at.
struct ClipTimeWindow {
	int32_t start = 0;
	int32_t end = 0;
};

/// @brief The clip navigation's window: the first and past-the-last columns' ticks at the clip's scroll and zoom, in
///        triplets when they are on.
[[nodiscard]] ClipTimeWindow clip_time_window();

/// @return Whether the current clip's view zooms in to fit the clip as it arrives (`clip_arrival_zoom`), asked of a
///         copy of the navigation.
[[nodiscard]] bool clip_arrival_would_zoom();

/// @brief Where a transition arrives: the root it changes to, whether that clip view zooms in to fit the clip as it
///        does, and whether its fade is skipped where the arrangement has started following (legacy's arranger had no
///        time to fade then).
struct ClipArrival {
	deluge::ports::view::RootKind root = deluge::ui::scenes::root_kind::kSession;
	bool zooms = false;
	bool no_fade_if_following = false;
};

/// @brief @p spec played on the shell, the UI held for @p hold until it arrives as @p arrival says: input waits for
///        the transition, and the fade after it holds the UI until it lands.
void play_clip_transition(const deluge::ui::scenes::services::ClipTransitionSpec& spec, ClipTransitionHold hold,
                          ClipArrival arrival);

/// @brief Every clip transition dropped as a boot finds it: the shell's tween stopped if a transition paints it, no
///        image kept and no arrival pending. A spec's rig runs it between cases, which share one shell.
void forget_clip_transitions();

/// @brief Before the shell ticks at @p now_ms: let go of a clip transition the UI has left, so it neither plays on nor
///        lands, and hand the host the arrival of one with no fade that the tick ends, so the tick draws its view.
void clip_transition_before_tick(uint32_t now_ms);

/// @brief After the shell's tick: hand the host a clip transition's arrival and landing, which change the root UI and
///        so never run beneath the tick.
void clip_transition_after_tick();

} // namespace deluge::gui
