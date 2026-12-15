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
#include "gui/ui/root_knobs.h"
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
	void setModLedStates();
	void setKnobIndicatorLevels();
	int32_t convertPatchCableKnobPosToIndicatorLevel(int32_t knobPos);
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
	bool renderMacros(int32_t column, uint32_t y, int32_t selectedMacro, RGB image[][kDisplayWidth + kSideBarWidth],
	                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);

	bool pendingParamAutomationUpdatesModLevels{};

	int32_t calculateKnobPosForDisplay(deluge::modulation::params::Kind kind, int32_t paramID, int32_t knobPos);
	void displayModEncoderValuePopup(deluge::modulation::params::Kind kind, int32_t paramID, int32_t newKnobPos,
	                                 PatchSource source1 = PatchSource::None, PatchSource source2 = PatchSource::None);
	void flushPendingModEncoderValuePopup();
	/// @brief Take a param popup another display path drew as this view's own, so the next
	///        `displayModEncoderValuePopup` compares against it and holds the display for it.
	/// @param kind         The param's kind.
	/// @param paramID      The param id within @p kind.
	/// @param displayValue The value shown, as `displayModEncoderValuePopup` compares it.
	/// @param source1      The first patch source, for `Kind::PATCH_CABLE`.
	/// @param source2      The second patch source, or `PatchSource::None`.
	void adoptModEncoderValuePopup(deluge::modulation::params::Kind kind, int32_t paramID, int32_t displayValue,
	                               PatchSource source1, PatchSource source2);
	void potentiallyMakeItHarderToTurnKnob(int32_t whichModEncoder, ModelStackWithAutoParam* modelStackWithParam,
	                                       int32_t newKnobPos);
	/// @brief MIDI follow's feedback for @p lane's param at @p knobPos.
	void sendMidiFollowFeedback(const deluge::bridge::LaneTarget& lane, int32_t knobPos);
	void sendMidiFollowFeedback(ModelStackWithAutoParam* modelStackWithParam = nullptr, int32_t knobPos = kNoSelection,
	                            bool isAutomation = false);

	// vu meter rendering
	bool potentiallyRenderVUMeter(RGB image[][kDisplayWidth + kSideBarWidth]);
	/// @brief Whether the VU meter shows: on, and the knobs on level/pan, or a clip's knobs while it already shows.
	[[nodiscard]] bool vuMeterShows() const;
	/// @brief Whether the VU meter shows, decided and kept as `potentiallyRenderVUMeter` decides it, for a view that
	///        draws the meter itself: nothing is drawn or marked to send, and the next legacy render draws it afresh.
	bool updateVUMeterShown();
	void potentiallyRenderAndSendVUMeter();
	/// @brief Did the last render draw the VU meter in the sidebar?
	[[nodiscard]] bool vuMeterRendered() const { return deluge::gui::ui::root_knobs::vu_cache().rendered; }

	int32_t calculateKnobPosForModEncoderTurn(deluge::modulation::params::Kind kind, int32_t knobPos, int32_t offset);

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
	int32_t getMaxYDisplayForVUMeter(float level);
	void renderVUMeter(int32_t maxYDisplay, int32_t xDisplay, RGB thisImage[][kDisplayWidth + kSideBarWidth]);

	// Timing constants for display arbitration in displayModEncoderValuePopup (in AudioEngine sample units)
	static constexpr uint32_t MIN_DISPLAY_OWNERSHIP_TIME = kSampleRate; // 1 second (minimum juggling time)
	static constexpr uint32_t DISPLAY_TIMEOUT = kSampleRate / 4;        // 0.25 seconds (ball drop timeout)
	static constexpr uint32_t MIN_UPDATE_INTERVAL = kSampleRate / 22;   // ~45ms (minimum perceptible update frequency)

	bool hasPendingModEncoderValuePopup = false;
	deluge::modulation::params::Kind pendingPopupKind = deluge::modulation::params::Kind::None;
	int32_t pendingPopupParamID = -1;
	int32_t pendingPopupKnobPos = 0;
	PatchSource pendingPopupSource1 = PatchSource::None;
	PatchSource pendingPopupSource2 = PatchSource::None;
};

extern View view;
