/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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
#include "gui/views/timeline_view.h"
#include "model/topology/topology_snapshot.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"

#include <expected>
#include <optional>

class InstrumentClip;
class Instrument;
class ParamManagerForTimeline;
class Instrument;
class ArpeggiatorSettings;
class NoteRow;
class Kit;
class Action;
class Drum;
class ModelStack;
class ModelStackWithNoteRow;
namespace deluge::storage {
struct AcquireResult;
}
namespace deluge::ui::scenes::bind {
enum class EditRefusal : uint8_t;
}
namespace deluge::gui::shell_host {
bool mute_track_in_arrangement(deluge::project::TrackId track);
bool solo_track_in_arrangement(deluge::project::TrackId track);
void begin_track_audition(deluge::project::TrackId track);
void end_track_audition(deluge::project::TrackId track);
std::expected<void, deluge::ui::scenes::bind::EditRefusal> change_track_type(deluge::project::TrackId track,
                                                                             deluge::project::TrackKind kind);
void open_track_preset_browser(deluge::project::TrackId track, deluge::project::TrackKind kind);
std::expected<void, deluge::ui::scenes::bind::EditRefusal> convert_track_to_audio(deluge::project::TrackId track);
std::expected<void, deluge::ui::scenes::bind::EditRefusal> delete_track(deluge::project::TrackId track);
} // namespace deluge::gui::shell_host

class ArrangerView final : public TimelineView {
public:
	ArrangerView();
	/// @brief The held pad's instance, found by its id in pressedClipInstanceOutput's instances.
	/// @return The instance as it is now, or nullopt when none is held or it has gone.
	[[nodiscard]] std::optional<deluge::model::InstanceView> pressed_instance() const;
	/// @return The held pad's instance's index in pressedClipInstanceOutput's instances, or nullopt.
	[[nodiscard]] std::optional<int32_t> pressed_instance_index() const;
	/// @brief Holds the pad on the instance @p id of @p output, naming it by its id, so an insert, removal or move of
	///        another instance leaves it named.
	void press_instance(Output& output, deluge::project::InstanceId id);
	/// @return The instance after the held pad's in pressedClipInstanceOutput's instances, or nullopt.
	[[nodiscard]] std::optional<deluge::model::InstanceView> instance_after_pressed() const;
	/// @brief Holds no pad: forgets the held instance and its output.
	void release_pressed_instance();
	/// @brief The instance last touched, found by its id in the output lastInteractedOutputIndex names.
	/// @return The instance as it is now, or nullopt when none is remembered or it has gone.
	[[nodiscard]] std::optional<deluge::model::InstanceView> last_interacted_instance() const;
	bool opened() override;
	void focusRegained() override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	ActionResult handleEditPadAction(int32_t x, int32_t y, int32_t velocity);
	ActionResult handleStatusPadAction(int32_t y, int32_t velocity, UI* ui);
	ActionResult handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui);
	ActionResult buttonAction(deluge::hid::Button b, bool on) override;
	ActionResult verticalEncoderAction(int32_t offset) override;
	void selectEncoderAction(int8_t offset) override;
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;

	void repopulateOutputsOnScreen(bool doRender = true);
	/// @brief The arrangement scrolled to its start and vertically to @p y_scroll through the arrangement scroll's
	///        host, the rows refilled even where the y scroll stays.
	void scroll_to_top_left(int32_t y_scroll);
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void drawMuteSquare(int32_t yDisplay, RGB thisImage[]);
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true) override;
	bool renderRow(ModelStack* modelStack, int32_t yDisplay, int32_t xScroll, uint32_t xZoom, RGB* thisImage,
	               uint8_t thisOccupancyMask[], int32_t renderWidth);
	void editPadAction(int32_t x, int32_t y, bool on);
	ActionResult horizontalEncoderAction(int32_t offset) override;
	void shiftAutomationHorizontally(int32_t offset, int32_t scroll_amount, Action* action);
	void shiftClipsHorizontally(int32_t offset, int32_t scroll_amount, Action* action);
	uint32_t getMaxLength() override;
	uint32_t getMaxZoom() override;
	void graphicsRoutine() override;
	[[nodiscard]] int32_t getNavSysId() const override { return NAVIGATION_ARRANGEMENT; }
	/// @brief @p output stepped @p offset presets; @p row is the screen row it shows on, or -1 off screen, which the
	///        completion writes and re-auditions only when that row is held.
	void navigateThroughPresets(Output* output, int32_t offset, int32_t row);
	/// @brief Refresh the mod-target display for the currently-held audition row's output.
	///
	/// Re-reads the held row's own output rather than being passed one, so it follows the drain's
	/// over-invalidation-never-loss policy. Called from drain_notifications() when
	/// Dirty::OutputChanged is set and this is the root UI.
	void refresh_held_row_mod_target();
	ActionResult timerCallback() override;
	void reassessWhetherDoingAutoScroll(int32_t pos = -1);
	void autoScrollOnPlaybackEnd();
	bool initiateXScroll(int32_t newScrollPos);
	[[nodiscard]] bool supportsTriplets() const override { return false; }
	bool putDraggedClipInstanceInNewPosition(Output* output);
	void tellMatrixDriverWhichRowsContainSomethingZoomable() override;
	void scrollFinished() override;
	void notifyPlaybackBegun() override;
	uint32_t getGreyedOutRowsNotRepresentingOutput(Output* output) override;
	void playbackEnded() override;
	void clipNeedsReRendering(Clip* clip) override;

	/// @brief The new-instrument pad gesture's follow-up, run by InstrumentLoad once the acquisition has landed.
	///
	/// Runs the WHOLE remainder of the pad press, not just the row placement: the audition sub-mode,
	/// the output name, the note and the mod-controllable all live here, because the pad handler
	/// returns the instant it dispatches and on the Embassy backing there is no Output on the row yet
	/// for it to act on. The audition half is gated on the finger still being down on the same pad --
	/// nothing else records a release for this gesture, since the press never entered
	/// UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION in the first place. A track made by its place, with no
	/// press, takes only the row placement.
	/// @param place The place in the song's track order the track takes (see PresetRequest::track_place).
	/// @param yPressed The screen row the track showed on at dispatch (see PresetRequest). The row it
	///        is drawn on is read again here from @p place and the scroll; the press goes on to audition it
	///        only when the two agree.
	/// @param yPressedRaw The audition-pad row the press landed on, before that clamp -- what the pad
	///        matrix is asked about; negative with no press.
	/// @param ui The UI the press came through, whose rows the repaint marks; null falls back to this
	///        view, matching exitSubModeWithoutAction().
	/// @param acquired The Synth InstrumentLoad acquired, or why there is none.
	void completeNewInstrument(int32_t place, int32_t yPressed, int32_t yPressedRaw, UI* ui,
	                           const deluge::storage::AcquireResult& acquired);
	/// @brief changeOutputType()'s follow-up: inline for MIDI/CV, which read no card; for Synth/Kit, on the interaction
	///        tier once InstrumentLoad has acquired the Instrument.
	/// @param acquired Synth/Kit: what InstrumentLoad acquired. nullptr for MIDI/CV.
	void completeChangeOutputType(OutputType newOutputType, Instrument* oldInstrument, int32_t yPressed,
	                              const deluge::storage::AcquireResult* acquired = nullptr);
	/// @brief navigateThroughPresets()'s follow-up; see completeChangeOutputType() for the tier split.
	/// @param acquired Synth/Kit: what InstrumentLoad acquired. nullptr for MIDI/CV.
	void completeNavigateThroughPresets(int32_t offset, Output* output, int32_t yPressed,
	                                    const deluge::storage::AcquireResult* acquired = nullptr);
	void exitSubModeWithoutAction(UI* ui = nullptr);
	bool transitionToArrangementEditor();
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override;
	void setLedStates();
	ActionResult verticalScrollOneSquare(int32_t direction);
	ActionResult horizontalScrollOneSquare(int32_t direction);

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;

	Output* outputsOnScreen[kDisplayHeight]{};
	int8_t yPressedEffective{};
	int8_t yPressedActual{};
	int8_t xPressed{};
	bool actionOnDepress{};
	uint32_t pressTime{};
	int32_t desiredLength{};
	int32_t originallyPressedClipActualLength{};
	bool pressedHead{};

	Output* pressedClipInstanceOutput{};
	int32_t pressedClipInstanceXScrollWhenLastInValidPosition{};
	bool pressedClipInstanceIsInValidPosition{};

	bool blinkOn{};

	bool doingAutoScrollNow;
	bool mustRedrawTickSquares{};

	int32_t autoScrollNumSquaresBehind{};

	int32_t lastInteractedOutputIndex;
	int32_t lastInteractedPos;
	uint8_t lastInteractedSection;

	int32_t lastInteractedArrangementPos;

	int32_t lastTickSquare{};

	int32_t xScrollWhenPlaybackStarted{};

	// ui
	UIType getUIType() override { return UIType::ARRANGER; }
	UIModControllableContext getUIModControllableContext() override { return UIModControllableContext::SONG; }

	/// @brief Whether an arrangement row or its audition pad is held: a selection, which may hold no clip.
	[[nodiscard]] bool holdingRow() const;
	Clip* getClipForSelection();

	void requestRendering(UI* ui, uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);

private:
	// The hosts of the status pad's mute and solo, of the audition pad and of the held row's type, preset browser,
	// conversion and deletion, which the pads and buttons call (shell_host.h).
	friend bool deluge::gui::shell_host::mute_track_in_arrangement(deluge::project::TrackId track);
	friend bool deluge::gui::shell_host::solo_track_in_arrangement(deluge::project::TrackId track);
	friend void deluge::gui::shell_host::begin_track_audition(deluge::project::TrackId track);
	friend void deluge::gui::shell_host::end_track_audition(deluge::project::TrackId track);
	friend std::expected<void, deluge::ui::scenes::bind::EditRefusal>
	deluge::gui::shell_host::change_track_type(deluge::project::TrackId track, deluge::project::TrackKind kind);
	friend void deluge::gui::shell_host::open_track_preset_browser(deluge::project::TrackId track,
	                                                               deluge::project::TrackKind kind);
	friend std::expected<void, deluge::ui::scenes::bind::EditRefusal>
	deluge::gui::shell_host::convert_track_to_audio(deluge::project::TrackId track);
	friend std::expected<void, deluge::ui::scenes::bind::EditRefusal>
	deluge::gui::shell_host::delete_track(deluge::project::TrackId track);

	/// The held pad's instance, by id, in pressedClipInstanceOutput's instances.
	std::optional<deluge::project::InstanceId> pressed_instance_;
	/// The instance last touched, by id, in the output lastInteractedOutputIndex names.
	std::optional<deluge::project::InstanceId> last_interacted_instance_;

	/// @brief @p output's type changed to @p newOutputType; @p row as navigateThroughPresets()'s.
	void changeOutputType(Output* output, OutputType newOutputType, int32_t row);
	void moveClipToSession();
	void auditionPadAction(bool on, int32_t y, UI* ui);
	void beginAudition(Output* output);
	void endAudition(Output* output, bool evenIfPlaying = false);
	/// @brief The drum the arranger auditions for @p kit: with an active clip, its row for a sound drum named SNAR,
	/// else
	///        the selected drum's row, else its first row's drum; with none, the drum named SNAR, else the selected
	///        drum, else the kit's first.
	Drum* getDrumForAudition(Kit* kit);
	void drawAuditionSquare(int32_t yDisplay, RGB thisImage[]);
	void setNoSubMode();
	void outputActivated(Output* output);
	void outputDeactivated(Output* output);
	/// @brief Enters @p clipInstance's clip.
	void transitionToClipView(const deluge::model::InstanceView& clipInstance);
	/// @brief Removes the instance @p id from @p output's arrangement, then its arrangement-only clip, recording into
	///        @p action (null: no undo). With @p clearingWholeArrangement only the clip's side runs.
	void deleteClipInstance(Output* output, deluge::project::InstanceId id, Action* action,
	                        bool clearingWholeArrangement = false);
	void clearArrangement();
	/// @brief The pad of @p clipInstance on row @p yDisplay was touched: its clip current, the touch remembered.
	void interactWithClipInstance(Output* output, int32_t yDisplay, const deluge::model::InstanceView& clipInstance);
	/// @brief Remembers @p clipInstance on row @p yDisplay as the instance last touched, by its id.
	void rememberInteractionWithClipInstance(int32_t yDisplay, const deluge::model::InstanceView& clipInstance);
	void auditionEnded();
	void goToSongView();
	bool renderRowForOutput(ModelStack* modelStack, Output* output, int32_t xScroll, uint32_t xZoom, RGB* image,
	                        uint8_t occupancyMask[], int32_t renderWidth, int32_t ignoreI);
	/// @brief Take the Synth a new-instrument gesture acquired: off the hibernation list, and set up without a clip.
	/// @return The Instrument, or nullptr when the acquisition failed (its error shown).
	Instrument* createNewInstrument(bool* instrumentAlreadyInSong, const deluge::storage::AcquireResult& acquired);
	/// @brief The new-instrument acquisition gesture: the empty row at `yPressed` named as a place in
	///        the song's order (first below the tracks, last above them) and a SYNTH track made there
	///        through `shell_host::create_track`, which asks InstrumentLoad for the acquisition (see
	///        completeNewInstrument(), which applies what it acquired).
	///
	/// This is the pad press's own `if (!output)` branch (auditionPadAction), factored out so the
	/// song-preview A/B harness's SongPreviewAcquireProbe can drive the SAME gesture entry point a pad
	/// press uses, rather than restating it. `yPressedEffective` is always written (the clamp runs
	/// before dispatch) and captured into the request as `yPressed` -- the completion must not read
	/// the member back. `outputsOnScreen[yPressedEffective]` is left untouched by
	/// this call; it is written once (if ever) by completeNewInstrument(), which is also where the
	/// rest of the press lives -- the handler returns straight after this and reads nothing back.
	/// @param yPressed The row the gesture was pressed on, before clamping.
	/// @param ui The UI the pad press came through -- ArrangerView, AutomationView or PerformanceView
	///        all drive these pads. Carried to the completion so its repaint marks the UI that is
	///        actually on screen; null means this view.
	void beginNewInstrumentAcquisition(int32_t yPressed, UI* ui = nullptr);
	uint32_t doActualRender(int32_t xScroll, uint32_t xZoom, uint32_t whichRows, RGB* image,
	                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t renderWidth,
	                        int32_t imageWidth);
	void renderDisplay();

	// edit pad actions
	void cloneClipInstanceToWhite(Output* output, int32_t x, int32_t y, int32_t xScroll);
	void createNewClipInstance(Output* output, int32_t x, int32_t y, int32_t squareStart, int32_t squareEnd,
	                           int32_t xScroll);
	/// @return The instance made on @p output at @p squareStart, held; nullopt when it could not be (shown).
	std::optional<deluge::model::InstanceView> createClipInstance(Output* output, int32_t y, int32_t squareStart);
	Clip* getClipForNewClipInstance(Output* output, Output* lastOutputInteractedWith,
	                                const std::optional<deluge::model::InstanceView>& lastClipInstance);
	Clip* getClipFromSection(Output* output);
	void adjustClipInstanceLength(Output* output, int32_t x, int32_t y, int32_t squareStart, int32_t squareEnd);
	/// @brief Deletes @p clipInstance, as a short press on its head does.
	void deleteClipInstance(Output* output, const deluge::model::InstanceView& clipInstance);
	/// @brief Gives the instance @p id, which plays no clip, a new arrangement-only clip of its length.
	void createNewClipForClipInstance(Output* output, deluge::project::InstanceId id);
	void recordEditPadPress(Output* output, const deluge::model::InstanceView& clipInstance, int32_t x, int32_t y,
	                        int32_t xScroll);

	friend class SongPreviewAcquireProbe;
	friend class PresetAcquireProbe;
	friend class ArrangerClipsProbe; // the undo gate's legs press the arranger's clip gestures // the preset-load
	                                 // gate's AQ legs drive the row audition's navigation
};

extern ArrangerView arrangerView;
