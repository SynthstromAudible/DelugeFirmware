/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "hid/button.h"
#include "hid/display/oled_canvas/canvas.h"
#include "model/clip/clip_minder.h"
#include "music/preset_scales.h"
#include "storage/preset_acquisition.h"

#include <cstdint>

class InstrumentClip;
class Output;
class ModelStack;

// This class performs operations on an InstrumentClip that are common to the instrument clip view, the automation
// view and the keyboard view.

class InstrumentClipMinder : public ClipMinder {
public:
	InstrumentClipMinder();
	virtual void displayOrLanguageChanged();
	/// @brief The card-free half of new-instrument creation, run once the acquisition has found a slot
	///        name -- see beginNewInstrumentAcquisition()'s doc for why every caller goes through that
	///        instead of this directly.
	///
	/// Acts on `clip`, the snapshot beginNewInstrumentAcquisition() took at dispatch time -- never
	/// getCurrentInstrumentClip() -- because the clip current when this actually runs may not be the
	/// clip the gesture was made on (see beginNewInstrumentAcquisition()'s doc). `clip->output->type`
	/// is read fresh here for the old-output-type check below, which is safe: it's a read THROUGH the
	/// snapshot, not a re-fetch of a different clip, the same way InstrumentClip::changeOutputType()'s
	/// leaf reads its own `output->type` fresh.
	/// @param clip The clip to create the instrument on/for. Song-owned; caller-snapshotted.
	/// @param newOutputType SYNTH or KIT (never MIDI/CV -- those never reach this function at all).
	/// @param is_dx Whether the new Synth should be FM (DX7). Ignored for KIT.
	/// @param acquired The unused slot name InstrumentLoad's walk found, or why there is none.
	/// @return Whether an instrument was actually created.
	bool createNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
	                         const deluge::storage::AcquireResult& acquired);
	/// @brief Ask InstrumentLoad for new-instrument creation. Non-virtual, matching
	///        changeOutputType()'s shape and for the same reason: an unqualified call from a derived
	///        class's own scope resolves to THIS version, which is exactly why `consumer` defaults to
	///        the base tail (`MinderNewInstrument`) rather than the clip view's fuller one; the clip
	///        view's and the keyboard's new-instrument gestures pass `ViewNewInstrument`/`KeyboardNewInstrument`
	///        explicitly instead.
	///
	/// Reads getCurrentInstrumentClip() exactly ONCE, here, at dispatch time -- the one legitimate live
	/// read, matching InstrumentClipMinder::changeOutputType()'s identical `setupModelStackWithCurrentClip()`
	/// call. The result is snapshotted into `request.clip`/`request.oldInstrument` so the completion
	/// acts on THIS clip, not on whatever is current when it actually runs; `PresetAcquirer::isStillLive()`
	/// then guards the completion the same way it does for every other clip-bearing consumer.
	/// @param newOutputType SYNTH or KIT.
	/// @param is_dx Whether the new Synth should be FM (DX7). Ignored for KIT.
	/// @param consumer Which completion runs once createNewInstrument() actually runs; see
	///        `PresetConsumer`.
	/// @return Whether the gesture was accepted (dispatched, not yet complete) -- false only for the
	///         clip-not-empty guard, which runs before any card access.
	bool beginNewInstrumentAcquisition(
	    OutputType newOutputType, bool is_dx = false,
	    deluge::storage::PresetConsumer consumer = deluge::storage::PresetConsumer::MinderNewInstrument);
	/// @brief The MinderNewInstrument completion: runs createNewInstrument() once the acquisition lands.
	///        No extra tail: createNewInstrument()'s bool is deliberately discarded.
	/// @param clip The snapshot beginNewInstrumentAcquisition() took; forwarded to createNewInstrument().
	/// @param newOutputType SYNTH or KIT.
	/// @param is_dx Whether the new Synth should be FM (DX7). Ignored for KIT.
	/// @param acquired Forwarded to createNewInstrument().
	void completeNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
	                           const deluge::storage::AcquireResult& acquired);
	void setLedStates();
	virtual void focusRegained();
	virtual ActionResult buttonAction(deluge::hid::Button b, bool on);
	/// @brief The note @p noteCode named in a passing popup; none in a chord layout, whose chord names itself.
	/// @return The popup's token, or 0 when none was raised.
	static deluge::base::notify::PopupToken drawActualNoteCode(int16_t noteCode);
	void cycleThroughScales();
	bool setScale(deluge::music::Scale newScale);
	void displayScaleName(deluge::music::Scale scale);
	void displayCurrentScaleName();
	void selectEncoderAction(int32_t offset);
	static void drawMIDIControlNumber(int32_t controlNumber, bool automationExists);
	static bool makeCurrentClipActiveOnInstrumentIfPossible(ModelStack* modelStack);
	/// @brief Change the current clip's output type. Non-virtual: an unqualified call from a derived
	///        class's own scope (e.g. KeyboardScreen's MIDI/CV buttons, which do not override this)
	///        resolves to THIS version, not a derived override -- which is exactly why `consumer`
	///        defaults to the base tail (`ViewChangeTypeMinder`) rather than the clip view's fuller
	///        one; the clip view's output-type gestures pass `ViewChangeType` explicitly instead.
	/// @param newOutputType The type to switch to.
	/// @param consumer Which completion runs once the swap (if any) actually happens; see
	///        `PresetConsumer`.
	/// @return Whether the gesture was accepted -- for Synth/Kit this means dispatched, not yet
	///         complete; see View::changeOutputType()'s doc.
	bool
	changeOutputType(OutputType newOutputType,
	                 deluge::storage::PresetConsumer consumer = deluge::storage::PresetConsumer::ViewChangeTypeMinder);

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas);

	static int16_t defaultRootNote; // Stores the calculated "default" root note between the user pressing the
	                                // scale-mode button and releasing it
	static bool toggleScaleModeOnButtonRelease;
	static uint32_t scaleButtonPressTime;
	static bool flashDefaultRootNoteOn;

	static uint8_t editingMIDICCForWhichModKnob;
};
