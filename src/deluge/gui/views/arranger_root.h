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
/// @brief What the code outside the arranger asks of it, whichever view hosts it: legacy's `ArrangerView` or the
///        arranger scene's root view. Each answer is legacy's own where legacy's view is the one asked.

#include "definitions_cxx.hpp"
#include "project/topology/ids.h"
#include "ui/gfx/grid/rgb.h"

#include <cstdint>
#include <optional>

class Clip;
class Output;
class RootUI;
class UI;

/// @brief The members of legacy's `ArrangerView` that the code still naming the arranger's view calls (the automation
///        view's arranger context), mixed into the arranger scene's root view: each forwards to the scene, the ports
///        or the arrangement's shared follow. Their names are legacy's, which those callers spell.
struct ArrangerLegacyMembers {
	/// @brief Whether the screen follows the play cursor: reads as the shared follow's `following()`, and takes
	///        `= false`, which stops it. Nothing else.
	struct FollowingNow {
		/// @brief Only `false` is taken: a follow starts where it is judged (`reassessWhetherDoingAutoScroll`), so
		///        `= true` does not compile.
		struct Off {
			consteval Off(bool following) { // NOLINT(google-explicit-constructor): `doingAutoScrollNow = false`
				if (following) {
					starts_only_where_judged();
				}
			}
			/// Not constexpr, so a `true` above is no constant expression.
			static void starts_only_where_judged();
		};
		[[nodiscard]] explicit operator bool() const;
		FollowingNow& operator=(Off off);
	};

	/// @brief A status pad of row @p y pressed (@p velocity non-zero) or let go under @p ui, which draws the arranger's
	///        sidebar: a mute, X held a solo, the record-arming view an arm.
	ActionResult handleStatusPadAction(int32_t y, int32_t velocity, UI* ui);
	/// @brief An audition pad of row @p y pressed or let go under @p ui: the track's audition, its names on the screen
	///        while it lasts.
	ActionResult handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui);
	/// @return The arrangement's length, in ticks.
	[[nodiscard]] uint32_t getMaxLength();
	/// @return The arrangement's widest zoom.
	[[nodiscard]] uint32_t getMaxZoom();
	/// @brief Whether the screen follows the play cursor, judged again at @p pos (-1: the arrangement's live position).
	void reassessWhetherDoingAutoScroll(int32_t pos = -1);

	/// @brief The arranger's sidebar, drawn by name by another root: its rows' status and audition pads, or the VU
	///        meter.
	bool render_sidebar_unhosted(uint32_t which_rows, RGB image[][kDisplayWidth + kSideBarWidth],
	                             uint8_t occupancy_mask[][kDisplayWidth + kSideBarWidth]);
	/// @brief The arranger's graphics routine, run by name by another root: the compressor's LEDs, the VU meter, the
	///        follow and the tick squares; the tempo is the arranger's screen's alone.
	void graphics_routine_unhosted();

	/// @brief Whether the screen follows the play cursor.
	FollowingNow doingAutoScrollNow; // NOLINT(readability-identifier-naming): legacy's name, which its callers spell
};

/// @name Which view hosts the arranger
/// @{
/// @brief The root view the arranger opens as: legacy's `ArrangerView`, or the arranger scene's root view once one is
///        set to host it.
[[nodiscard]] RootUI& arrangerRootView();
/// @brief The arranger hosted on @p view, the arranger scene's root view (null: legacy's `ArrangerView` again). Until
///        the arranger scene is legacy's view's replacement, only the differential rig hosts it so.
void arrangerHostOn(RootUI* view);
/// @}

/// @brief Whether @p ui is the arranger.
[[nodiscard]] bool arrangerIs(UI* ui);
/// @brief Whether @p ui is the arranger scene's root view, not legacy's `ArrangerView`.
[[nodiscard]] bool arrangerIsScene(UI* ui);
/// @brief Whether @p ui is the arranger showing the song's screen, no instance held alone (X held over the hold shows
///        it): the tempo and the root note are drawn on it rather than popped up.
[[nodiscard]] bool arrangerShowsSongScreen(UI* ui);
/// @brief Whether the arranger holds an instance's pad: legacy's view in its instance-hold mode, or the scene's hold.
[[nodiscard]] bool arrangerHoldingInstance();
/// @brief Whether the arranger holds an instance's pad or a track's audition pad.
[[nodiscard]] bool arrangerHoldingRow();
/// @brief The clip MIDI follow acts on in the arranger: the held instance's, or the held track's first clip; null
///        with neither held.
[[nodiscard]] Clip* arrangerClipForSelection();
/// @brief The track of the row whose pad is held (an instance's or an audition pad), null with none: its clip decides
///        whether the CLIP LED blinks for the automation view.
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

/// @brief Whether the screen follows the play cursor, judged again at @p pos (none: the arrangement's live position).
void arrangerReassessFollow(std::optional<int32_t> pos = std::nullopt);
/// @brief The held instance's release does nothing more: playback moved under it.
void arrangerKeepPressFromActing();
/// @brief The tick squares sent again at the next frame.
void arrangerRedrawTickSquares();
/// @brief Playback began with the arrangement scrolled to @p x_scroll: the shared follow's start scroll, for the
///        playback side, which may not include the follow's header.
void arrangerPlaybackStartedWithScroll(int32_t x_scroll);
/// @brief Every hold ends as a release that does nothing ends it (a track's audition, an instance's hold), with the
///        knobs' stutter and MIDI learn: a new output made under the arranger.
void arrangerExitSubModeWithoutAction();
/// @brief The rows read again from the arrangement's row scroll, and drawn again when @p redraw (an undo, a new
///        output made under the arranger).
void arrangerRefreshRows(bool redraw);
/// @brief The arrangement's row scroll moved under legacy's view, which keeps its own rows: they are read again. The
///        scene reads its rows where it scrolls them.
void arrangerRowsScrolled();
/// @brief The arrangement at the left edge, its rows scrolled to @p y_scroll and read again: a stem export's next track
///        in view.
void arrangerScrollToTopLeft(int32_t y_scroll);
/// @brief The held track's row now plays another clip: the knobs go to the row's track again.
void arrangerRefreshHeldRowModTarget();

/// @name A track's landing, which legacy's view takes on its own rows, screen and LEDs: none while the arranger scene
///       is the root, which reads the landing from the song's tracks and draws its own.
/// @{
/// @brief @p old's track became @p now, a new type.
void arrangerTrackTypeChanged(const Output* old, Output& now);
/// @brief @p old's track stepped to @p now, its next preset.
void arrangerTrackPresetStepped(const Output* old, Output& now);
/// @brief @p output, made from the audition pad on @p pad_row, landed at @p place in the song's order (@p between:
///        among the tracks), showing on @p row; @p ui is the view to draw.
void arrangerNewTrackLanded(Output& output, int32_t place, bool between, int32_t row, int32_t pad_row, UI* ui);
/// @brief @p old's row now shows @p now: a track converted.
void arrangerRowOutputReplaced(const Output* old, Output& now);
/// @brief The held track was deleted: its audition over, the rows read again and drawn.
void arrangerTrackDeleted();
/// @}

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
/// @brief While the fade into the arranger runs (an implode has ended), the arranger's pads as the scene draws them
///        into the transition store's fade-to rows: what the fade ends on. The scene's root view runs it as it opens.
void arrangerPadsIntoFadeStore();
/// @}
