/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

/// @file
/// @brief What the code outside the arranger asks of it: the arranger scene's answers, and the transitions into a
///        clip's view and back. The root view itself, `arrangerView`, is declared in `arranger_view.h`.

#include "definitions_cxx.hpp"
#include "project/topology/ids.h"
#include "ui/gfx/grid/rgb.h"

#include <cstdint>
#include <optional>

class Clip;
class Output;
class UI;

/// @brief The members the automation view's arranger context calls on the arranger's root view by name, mixed into
///        that view: each forwards to the scene or the ports. Their names are the ones those callers spell.
struct ArrangerLegacyMembers {
	// NOLINTBEGIN(readability-identifier-naming): the names their callers spell
	/// @brief An audition pad of row @p y pressed or let go under @p ui: the track's audition, its names on the screen
	///        while it lasts.
	ActionResult handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui);
	/// @return The arrangement's length, in ticks.
	[[nodiscard]] uint32_t getMaxLength();
	/// @return The arrangement's widest zoom.
	[[nodiscard]] uint32_t getMaxZoom();
	// NOLINTEND(readability-identifier-naming)

	/// @brief The arranger's graphics routine, run by name by another root: the follow of the play cursor, which
	///        redraws that root's pads when it scrolls the arrangement.
	void graphics_routine_unhosted();
};

/// @brief Whether @p ui is the arranger's root view.
[[nodiscard]] bool arrangerIs(UI* ui);
/// @brief The arranger opened as the root (`changeRootUI`), for the code that may not include `arranger_view.h`.
void arrangerOpenAsRoot();
/// @brief Whether the arranger is on screen: its root view is the root, or another root draws its sidebar (the
///        automation view's arranger context, the performance view over the arranger).
[[nodiscard]] bool arrangerOnScreen();
/// @brief Whether @p ui is the arranger showing the song's screen, no instance held alone (X held over the hold shows
///        it): the tempo and the root note are drawn on it rather than popped up.
[[nodiscard]] bool arrangerShowsSongScreen(UI* ui);
/// @brief Whether the arranger holds an instance's pad.
[[nodiscard]] bool arrangerHoldingInstance();
/// @brief Whether the arranger holds an instance's pad or a track's audition pad.
[[nodiscard]] bool arrangerHoldingRow();
/// @brief The clip MIDI follow acts on in the arranger: the held instance's, or the held track's first clip; null
///        with neither held.
[[nodiscard]] Clip* arrangerClipForSelection();
/// @brief The track of the row whose instance pad is held, or the track held by its audition pad, null with none: its
///        clip decides whether the CLIP LED blinks for the automation view.
[[nodiscard]] Output* arrangerHeldRowOutput();
/// @brief Where the held instance's pad sits, in ticks: the tempo shown and edited while an instance is held alone is
///        the tempo there. None with no instance held, or with X held over the hold.
[[nodiscard]] std::optional<int32_t> arrangerPressedPos();
/// @brief Where a held instance's playback starts: the last main pad pressed's column start, -1 before any.
[[nodiscard]] int32_t arrangerLastInteractedArrangementPos();
/// @brief Where arrangement column @p column starts, in ticks, at the arrangement's scroll and zoom.
[[nodiscard]] int32_t arrangerColumnPos(int32_t column);
/// @brief The arrangement's length, in ticks: the furthest end of any track's instances.
[[nodiscard]] uint32_t arrangerMaxLength();

/// @brief One frame of the arranger while another root draws its sidebar (the automation view's arranger context): the
///        arranger's graphics routine for another root, run by that root's frame.
void arrangerFrameUnderAnotherRoot();

/// @brief The record-arming view's mode is the UI's while @p arming under the automation view's arranger context, as
///        the arranger's view holds it; a mode the root holds of its own is left as it is, and the arranger's root and
///        the performance view over it read the view from the arranger's scene. The shared record-arming view's hook
///        (`shared_record_arming`).
void arrangerArmingModeFollows(bool arming);
/// @brief A track's row audition's mode is the UI's while @p held, under another root drawing the arranger's sidebar,
///        as the arranger's view holds it; let go, the mode ends unless the UI holds another.
void arrangerRowAuditionModeFollows(bool held);
/// @brief Whether a track's row audition holds the UI's mode, the arranger's own press on an empty row included.
[[nodiscard]] bool arrangerRowAuditionModeHeld();
/// @brief The track the arranger's scene holds by its audition pad, if any: under another root that draws its sidebar,
///        the track whose names that root's screen shows while it is held.
[[nodiscard]] std::optional<deluge::project::TrackId> arrangerHeldTrack();
/// @brief A press (@p velocity nonzero) or release on the arranger's audition pad in row @p y, under the root @p ui
///        drawing the arranger's sidebar, taken as the arranger's own audition pad takes it.
ActionResult arrangerAuditionPadUnder(int32_t y, int32_t velocity, UI* ui);

/// @brief Whether the screen follows the play cursor, judged again at @p pos (none: the arrangement's live position).
void arrangerReassessFollow(std::optional<int32_t> pos = std::nullopt);
/// @brief The held instance's release does nothing more: playback moved under it.
void arrangerKeepPressFromActing();
/// @brief Playback began with the arrangement scrolled to @p x_scroll: the shared follow's start scroll, for the
///        playback side, which may not include the follow's header.
void arrangerPlaybackStartedWithScroll(int32_t x_scroll);
/// @brief Every hold ends as a release that does nothing ends it (a track's audition, an instance's hold), with the
///        knobs' stutter and MIDI learn: a new output made under the arranger.
void arrangerExitSubModeWithoutAction();
/// @brief The rows read again from the arrangement's row scroll, and drawn again when @p redraw (an undo, a new
///        output made under the arranger).
void arrangerRefreshRows(bool redraw);
/// @brief The arrangement at the left edge, its rows scrolled to @p y_scroll and read again: a stem export's next track
///        in view.
void arrangerScrollToTopLeft(int32_t y_scroll);
/// @brief The held track's row now plays another clip: the knobs go to the row's track again.
void arrangerRefreshHeldRowModTarget();

/// @brief A track was made, changed or deleted: the arranger scene takes it now while another root draws the arranger's
///        sidebar (the automation view's arranger context), which hands the scene no model change of its own.
void arrangerTracksChanged();

/// @name Undo's animations
/// @{
/// @brief The arrangement slid to @p scroll (undo's scroll), when it moves by more than a square.
/// @return Whether it slides: otherwise the caller sets the scroll itself.
bool arrangerInitiateXScroll(int32_t scroll);
/// @brief The arrangement's zoom, already the song's, slid from @p zoom_before by @p zoom_magnitude doublings to
///        @p scroll (undo's zoom).
void arrangerInitiateXZoom(int32_t zoom_magnitude, int32_t scroll, uint32_t zoom_before);
/// @}

/// @name The transitions into a clip's view and back
/// @{
/// @brief The session's held clip arrives held in the arranger (SESSION with a clip held): its instance
///        @p instance on @p output, just placed @p later_by ticks after the pressed position and @p length long, held
///        by the pad (@p x, @p y), its release doing nothing more, then moved back under the pad where it may go.
void arrangerHoldFromSession(Output& output, deluge::project::InstanceId instance, int32_t length, int32_t later_by,
                             uint8_t x, uint8_t y);
/// @brief Into @p clip's view from the instance at pad (@p x, @p y) that starts at @p instance_start: the clip's
///        scroll and zoom set from the arrangement's, then its explode (an audio clip's waveform, or straight there
///        with no sample). A null @p clip (gone before the way in could begin) ends the hold the way in kept.
/// @return Whether the way into the clip began.
bool arrangerTransitionToClip(Clip* clip, uint8_t x, uint8_t y, int32_t instance_start);
/// @brief From the current clip's view back to the arranger: its implode onto the instance it was entered from, the
///        rows scrolled to show the instance's track (an audio clip with no sample goes straight back).
/// @return Whether the way back began: false when the instance is gone or holds another clip.
bool arrangerTransitionToArrangementEditor();
/// @}
