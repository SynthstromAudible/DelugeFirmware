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

#include "definitions_cxx.hpp"
#include "gui/colour/colour.h"
#include "hid/button.h"
#include "io/midi/learned_midi.h"
#include "model/model_stack.h"
#include "modulation/params/param.h"
#include "processing/audio_output.h"
#include "project/owner_key.h"
#include "storage/preset_acquisition.h"
#include "ui/controls/knob_focus.h"
#include <atomic>
#include <cstdint>
#include <optional>

class InstrumentClip;
class NoteRow;
class UI;
class ParamManagerForTimeline;
class RootUI;
class ParamManagerForTimeline;
class MelodicInstrument;
class Drum;
class Instrument;
class TimelineCounter;
class Clip;
class Output;
class AudioClip;
class ModelStackWithThreeMainThings;
class ParamManagerForTimeline;
class LearnedMIDI;
class Kit;
class Song;
namespace deluge::bridge {
struct LaneTarget;
}

// A view is where the user can interact with the pads - song view, Clip view, automation view and keyboard view.
// (Is that still a good description? This class is a bit of a mishmash of poorly organised code, sorry.)

/// Assorted utilities for manging the user interface.
class View {
public:
	View();
	/// @brief [audio] An automated value of @p owner's changed during playback. Only records it, for the UI routine to
	///        arm the display and MIDI feedback timers (handleParamAutomationNotice()): no UI state is read or written
	///        on the render tier (main #5362). Counts for the knobs when they move @p owner, for the sound menu when it
	///        edits @p owner.
	void notifyParamAutomationOccurred(const deluge::project::OwnerKey& owner, bool updateModLevels = true);
	/// @brief [interaction] Arms the automation display and MIDI feedback timers for the changes recorded since the
	///        last call; a change to the sound menu's params counts only while the menu is still open.
	void handleParamAutomationNotice();
	void displayAutomation();
	void displayOutputName(Output* output, bool doBlink = true, Clip* clip = nullptr);
	void instrumentChanged(ModelStackWithTimelineCounter* modelStack, Instrument* newInstrument);
	/// @brief Move `modelStack`'s clip's instrument to the next/previous preset in its folder.
	/// @param offset Scroll direction/amount to move through the folder's presets.
	/// @param modelStack The caller's stack-local model stack; NOT carried past this call -- the
	///        Synth/Kit arm rebuilds its own from `clip` once the acquisition lands.
	/// @param doBlink Whether the redrawn output name should blink.
	void navigateThroughPresetsForInstrumentClip(int32_t offset, ModelStackWithTimelineCounter* modelStack,
	                                             bool doBlink = false);
	/// @brief navigateThroughPresetsForInstrumentClip()'s follow-up: from InstrumentLoad once the
	///        acquisition has landed for Synth/Kit, inline for MIDI/CV.
	/// @param offset Scroll direction/amount, carried from the dispatching call.
	/// @param clip The clip the gesture was made on (Song-owned; safe while the acquisition is out).
	/// @param doBlink Whether the redrawn output name should blink.
	/// @param acquired Synth/Kit: what InstrumentLoad acquired. nullptr for MIDI/CV.
	void completeNavigateThroughPresetsForInstrumentClip(int32_t offset, InstrumentClip* clip, bool doBlink,
	                                                     const deluge::storage::AcquireResult* acquired = nullptr);
	void navigateThroughAudioOutputsForAudioClip(int32_t offset, AudioClip* clip, bool doBlink = false);
	/// @brief Change `modelStack`'s clip to a new output type: through an InstrumentLoad acquisition
	///        for Synth/Kit, inline for MIDI/CV.
	/// @param newOutputType The type to switch to.
	/// @param modelStack The caller's stack-local model stack; NOT carried past this call -- see
	///        navigateThroughPresetsForInstrumentClip()'s doc for why.
	/// @param doBlink Whether the redrawn output name should blink.
	/// @param consumer Which caller's completion the acquisition (once it runs) hands off to; see
	///        `PresetConsumer` -- `InstrumentClipMinder`/`SessionView` pass their own value so their
	///        redraw/LED tail runs from that completion instead of firing here before the swap has
	///        actually happened.
	/// @return `true` once the gesture is accepted -- for Synth/Kit this means DISPATCHED, not yet
	///         complete; a caller that needs to know whether the swap actually succeeded has to wait
	///         for its completion to run, exactly as the arranger's own changeOutputType() works.
	bool changeOutputType(OutputType newOutputType, ModelStackWithTimelineCounter* modelStack, bool doBlink = false,
	                      deluge::storage::PresetConsumer consumer = deluge::storage::PresetConsumer::ViewChangeType);
	/// @brief changeOutputType()'s follow-up: from InstrumentLoad for Synth/Kit, inline for MIDI/CV.
	///        Does the core swap and the View-level redraw only -- no caller-specific tail. Callers
	///        that need one route through completeChangeOutputTypeFor() instead, which this backs.
	/// @param newOutputType The type that was switched to.
	/// @param clip The clip the gesture was made on (Song-owned; safe while the acquisition is out).
	/// @param doBlink Whether the redrawn output name should blink.
	/// @param acquired Synth/Kit: what InstrumentLoad acquired. nullptr for MIDI/CV.
	/// @return Whether the swap actually succeeded (the real outcome, not a dispatch acknowledgement).
	bool completeChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
	                              const deluge::storage::AcquireResult* acquired = nullptr);
	/// @brief Routes a completed (or synchronously-run) changeOutputType() to the completion its
	///        `consumer` asked for, so the caller-specific redraw/LED tail runs from exactly ONE place
	///        regardless of whether the acquisition was dispatched (Synth/Kit) or ran inline (MIDI/CV)
	///        -- never both, and never before the swap in completeChangeOutputType() above has run.
	/// @param consumer Which caller dispatched the original changeOutputType() call.
	/// @param newOutputType The type that was switched to.
	/// @param clip The clip the gesture was made on (Song-owned; safe while the acquisition is out).
	/// @param doBlink Whether the redrawn output name should blink.
	/// @param acquired Synth/Kit: what InstrumentLoad acquired. nullptr for MIDI/CV.
	/// @return Whether the swap actually succeeded.
	bool completeChangeOutputTypeFor(deluge::storage::PresetConsumer consumer, OutputType newOutputType,
	                                 InstrumentClip* clip, bool doBlink,
	                                 const deluge::storage::AcquireResult* acquired = nullptr);
	void drawOutputNameFromDetails(OutputType outputType, int32_t slot, int32_t subSlot, char const* name,
	                               bool isNameEmpty, bool editedByUser, bool doBlink, Clip* clip = nullptr);
	void activateMacro(uint32_t y);
	Clip* findNextClipForOutput(Output* output);

	bool pendingParamAutomationUpdatesModLevels{};

	/// @brief MIDI follow's feedback for @p lane's param at @p knobPos.
	void sendMidiFollowFeedback(const deluge::bridge::LaneTarget& lane, int32_t knobPos);
	void sendMidiFollowFeedback(ModelStackWithAutoParam* modelStackWithParam = nullptr, int32_t knobPos = kNoSelection,
	                            bool isAutomation = false);

#if defined(DELUGE_HOST)
	/// @brief Host only: start or stop counting the render blocks that change the knobs' render-visible words, and
	///        reset the count. Off by default, so a threaded host render never reads them for it.
	static void watchRenderStackWrites(bool on);
	/// @brief Host only: how many render blocks changed the knobs' render-visible words while watched.
	static int32_t renderStackWrites();
	/// @brief Host only: put around a render block; counts it when the knobs' words differ at its end from its start.
	///        Reads them on the render: a probe for the single-executor golden_vt_render, not for use under the TSan
	///        lens.
	class RenderBlockStackWatch {
	public:
		RenderBlockStackWatch();
		~RenderBlockStackWatch();
		RenderBlockStackWatch(const RenderBlockStackWatch&) = delete;
		RenderBlockStackWatch& operator=(const RenderBlockStackWatch&) = delete;

	private:
		bool watching_;
		std::optional<deluge::project::OwnerKey> ownerBefore_;
	};
#endif

private:
	/// @brief MIDI follow's feedback for param @p paramId of @p collection (null: no param) at @p knobPos.
	void sendMidiFollowFeedbackFor(ParamCollection* collection, int32_t paramId, int32_t knobPos, bool isAutomation);
	static constexpr uint8_t kParamNoticeKnobs = 1;
	static constexpr uint8_t kParamNoticeSoundMenu = 2;
	static constexpr uint8_t kParamNoticeModLevels = 4;
	/// The automation changes the render recorded and the UI routine has not taken: the render ORs bits in and the UI
	/// routine exchanges them for 0, so neither loses the other's.
	std::atomic<uint8_t> paramAutomationNotice_{};

	// vu meter rendering
};

extern View view;
