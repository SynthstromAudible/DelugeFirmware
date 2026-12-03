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

#include "definitions_cxx.hpp"
#include "music/accidental_display.h"
#include "music/spelling.h"
#include "ui/gfx/grid/rgb.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

class InstrumentClip;
class NoteRow;
class ModelStackWithTimelineCounter;
class ModelStackWithNoteRow;
class TimelineView;
namespace deluge::gui::ui::note_edit {
struct Press;
}

/// @brief How the legacy instrument clip view draws and routes accidentals (music/accidental_display.h decides).
///
/// In a scale-mode clip an accidental has no row of its own: it is drawn, washed out, on the in-scale row it hangs off,
/// and a press there may be for it.
class AccidentalRows {
public:
	/// @brief Which pitches hide behind which pad rows, for the current clip in the song's key: make one per render or
	///        press and ask it about each row.
	class Layout {
	public:
		/// For the current clip.
		Layout();
		/// @return False if the current clip has no hidden rows at all (a kit, or not in scale mode).
		[[nodiscard]] bool mayHaveHiddenRows() const { return clip_ != nullptr; }
		/// @return The pitches drawn on the in-scale row at @p yDisplay; none when there are none.
		[[nodiscard]] std::optional<deluge::music::PitchRange> hiddenYNotes(int32_t yDisplay) const;
		/// @return The hidden pitch a press on (@p xDisplay, @p yDisplay) is for: none when the square's in-scale note
		///         (in @p inScaleRow, which may be null) or no note at all is there.
		[[nodiscard]] std::optional<int16_t> pressedHiddenYNote(int32_t yDisplay, int32_t xDisplay, NoteRow* inScaleRow,
		                                                        int32_t inScaleLoopLength) const;

	private:
		InstrumentClip* clip_ = nullptr; ///< Null if the clip has no hidden rows
		std::optional<deluge::music::SpelledKey> key_;
	};

	/// @return The current clip's NoteRow a held press is on: the hidden one it was routed to (`accidental_pitch`),
	/// else
	///         the one shown at its row on screen; null if there is none.
	static NoteRow* noteRowForPress(const deluge::gui::ui::note_edit::Press& press, int32_t* getIndex = nullptr);
	static ModelStackWithNoteRow* noteRowForPress(const deluge::gui::ui::note_edit::Press& press,
	                                              ModelStackWithTimelineCounter* modelStack);

	/// @return The pitch to audition for the pad row at @p yDisplay, whose own pitch is @p yNoteOfRow: on a note-on,
	///         the hidden pitch a press held on the row is on, if any, kept so that the note-off goes to it too.
	int32_t auditionYNote(bool on, uint8_t yDisplay, int32_t yNoteOfRow);

	/// @brief Draws the notes of the current clip's hidden rows @p hidden onto the pad row's @p image, washed out; the
	///        row's own notes, already drawn and marked in @p occupancyMask (not null), keep any square they share.
	static void render(deluge::music::PitchRange hidden, RGB rowColour, bool allowNoteTails, TimelineView* view,
	                   RGB* image, uint8_t* occupancyMask, int32_t renderWidth, int32_t xScroll, uint32_t xZoom);

private:
	/// Per pad row, the hidden pitch being auditioned on it, if any.
	std::array<std::optional<int16_t>, kDisplayHeight> auditionedHiddenYNote_{};
};
