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

#include "model/clip/instrument_clip_minder.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/clip_screen.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_engine.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_minder.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/edits/change_scale.h"
#include "model/edits/edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_held.h"
#include "model/session/output_swaps.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "serialization/value.h"
#include "storage/load/preset_acquirer.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/services/clip_notices.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/notify.h"

#include <etl/string.h>

import std.compat;
import deluge.music.core;

using namespace deluge;

int16_t InstrumentClipMinder::defaultRootNote;
bool InstrumentClipMinder::toggleScaleModeOnButtonRelease;
uint32_t InstrumentClipMinder::scaleButtonPressTime;
uint8_t InstrumentClipMinder::editingMIDICCForWhichModKnob;

InstrumentClipMinder::InstrumentClipMinder() {
}

void InstrumentClipMinder::selectEncoderAction(int32_t offset) {
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	if (currentUIMode == UI_MODE_SELECTING_MIDI_CC) {
		deluge::ui::scenes::services::show_midi_cc(deluge::gui::shell_host::clip_screen().turn_midi_cc(
		    static_cast<int8_t>(offset), Buttons::isButtonPressed(deluge::hid::button::SELECT_ENC)));
	}
	else {
		deluge::gui::shell_host::clip_screen().navigate_presets(static_cast<int8_t>(offset));
	}
}

// GCC is fine with 29 or 5 for the size, but does not like that it could be either
#pragma GCC push
#pragma GCC diagnostic ignored "-Wstack-usage="
void InstrumentClipMinder::drawMIDIControlNumber(int32_t controlNumber, bool automationExists) {

	etl::string<30> buffer;

	MIDIInstrument* midiInstrument = (MIDIInstrument*)getCurrentOutput();
	bool usedCustomName = midiInstrument->appendCCName(buffer, controlNumber);
	bool doScroll = usedCustomName && buffer.size() > 4;

	if (automationExists) {
		buffer.append("\n");
		buffer.append("(automated)");
	}
	(void)deluge::base::notify::notice_popup(buffer.c_str(), 0, true);
}
#pragma GCC pop
// Ask InstrumentLoad for new-instrument creation: naming a free preset slot reads the card, which
// InstrumentLoad's walk does before createNewInstrument() below runs with the name it found. The
// clip-not-empty guard runs HERE, before any card access, matching deluge::model::output_swaps::change_output_type()'s
// identical guard (InstrumentClip::changeOutputType(), that leaf's equivalent, carries no copy of it either).
bool InstrumentClipMinder::beginNewInstrumentAcquisition(OutputType newOutputType, bool is_dx,
                                                         deluge::storage::PresetConsumer consumer) {
	OutputType oldOutputType = getCurrentOutputType();
	InstrumentClip* clip = getCurrentInstrumentClip();

	// don't allow clip type change if clip is not empty
	// only impose this restriction if switching to/from kit clip
	if ((oldOutputType != newOutputType) && ((oldOutputType == OutputType::KIT) || (newOutputType == OutputType::KIT))
	    && (!clip->isEmpty() || !clip->output->isEmpty())) {
		return false;
	}

	deluge::storage::PresetRequest request{
	    .consumer = consumer,
	    .outputType = newOutputType,
	    .isDx = is_dx,
	    // Snapshotted, not re-read by the completion: the clip current when the completion runs may
	    // not be the clip this gesture was made on. `oldInstrument` doubles as the liveness guard
	    // PresetAcquirer's follow-up already applies to every other clip-bearing consumer -- if `clip`'s
	    // output is gone by the time this runs, the completion is skipped rather than acting on a
	    // clip that may have moved on to something else entirely.
	    .oldInstrument = (Instrument*)clip->output,
	    .clip = clip,
	};
	// The acquisition may still fail once it runs (no unused slot, OOM, etc); the gesture itself was
	// accepted here, so report success and let the completion surface any error, exactly as
	// deluge::model::output_swaps::change_output_type() does.
	return deluge::storage::load::presetAcquirer.dispatch(request);
}

// The MinderNewInstrument completion. No extra tail: createNewInstrument()'s bool is deliberately
// discarded.
void InstrumentClipMinder::completeNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
                                                 const deluge::storage::AcquireResult& acquired) {
	createNewInstrument(clip, newOutputType, is_dx, acquired);
}

// Run by InstrumentLoad once the acquisition has landed, reached only through
// beginNewInstrumentAcquisition(). Reads no card: `acquired` carries the slot name. Acts on `clip`
// (the dispatch-time snapshot) throughout, not getCurrentInstrumentClip()/getCurrentOutput() -- see
// this function's doc.
InstrumentClip* InstrumentClipMinder::createNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
                                                          const deluge::storage::AcquireResult& acquired) {
	Error error;

	OutputType oldOutputType = clip->output->type;

	// Only a clip screen asks for a new instrument: never the song view.
	bool shouldReplaceWholeInstrument = currentSong->shouldOldOutputBeReplaced(clip, /*from_song_view=*/false);

	std::string newName = acquired.name; // the unused slot the acquisition's walk found

	// Reachable only via `goto gotError` from the error paths below.
	if (false) {
gotError:
		deluge::base::notify::notice(error);
		return nullptr;
	}

	error = acquired.error;
	if (error != Error::NONE) {
		goto gotError;
	}

	if (newName.empty()) {
		(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_NO_FURTHER_UNUSED_INSTRUMENT_NUMBERS,
		                                         0, false);
		return nullptr;
	}

	ParamManagerForTimeline newParamManager;
	Instrument* newInstrument = StorageManager::createNewInstrument(newOutputType, &newParamManager);
	if (!newInstrument) {
		error = Error::INSUFFICIENT_RAM;
		goto gotError;
	}

	// Set dirPath.
	newInstrument->setDirPath(getInstrumentFolder(newOutputType));

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E059", "H059");

	clip->backupPresetSlot();

	if (newOutputType == OutputType::KIT) {
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_NEW_KIT_CREATED,
		                             deluge::base::notify::Notice::Kind::Console);
	}
	else {
		if (is_dx) {
			deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_NEW_FM_SYNTH_CREATED,
			                             deluge::base::notify::Notice::Kind::Console);
		}
		else {
			deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_NEW_SYNTH_CREATED,
			                             deluge::base::notify::Notice::Kind::Console);
		}
	}

	if (newOutputType == OutputType::SYNTH) {
		((SoundInstrument*)newInstrument)->setupAsBlankSynth(&newParamManager, is_dx);
	}

	// One undo step: the whole instrument replaced, or the clip alone moved to the new one's track. Its params are
	// held for its first clip, which the swap finds them for. A kit on either side swaps the clip for a copy in its
	// place, which what follows touches.
	deluge::bridge::hold_params(*newInstrument, nullptr, &newParamManager, true);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const std::optional<deluge::edits::ClipPlace> place = deluge::edits::place_of(*currentSong, *clip);
	error = shouldReplaceWholeInstrument
	            ? deluge::edits::replace_track(ctx, *static_cast<Instrument*>(clip->output), *newInstrument,
	                                           deluge::edits::kTrackStep, nullptr, false)
	            : deluge::edits::move_clip_to_output(ctx, *clip, *newInstrument, deluge::edits::kTrackStep);
	if (error != Error::NONE) {
		goto gotError; // the song's pool has the new instrument
	}
	clip = static_cast<InstrumentClip*>(deluge::edits::clip_at(*currentSong, place));
	if (clip == nullptr) {
		error = Error::BUG;
		goto gotError;
	}
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

	newInstrument->editedByUser = true;
	newInstrument->mightExistOnCard = false;

	if (newOutputType == OutputType::KIT) {
		// If we weren't a Kit already...
		if (oldOutputType != OutputType::KIT) {
			clip->yScroll = 0;
		}

		// Or if we were...
		else {
			clip->ensureScrollWithinKitBounds();
		}
	}

	deluge::model::output_swaps::instrument_changed(modelStack, newInstrument);

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E060", "H060");

	// Deliberately still live, not passed `clip`: setLedStates() reflects whatever IS on screen right
	// now, the same as every other completion's LED/redraw tail (ViewChangeTypeMinder's arm, View::
	// completeChangeOutputType()'s recolour/repaint) -- it is a "show the truth" call, not part of the
	// acquisition's own logic, so it stays on the established live-read exception those share.
	setLedStates();

	deluge::edits::trackSettingFor(*newInstrument, "name",
	                               deluge::serialization::Value::make_text(std::string{newName}));

	if (is_dx) {
		// Site 11 of `gui/ui/menu_entry.cpp`'s table: "DX7 source" on the new FM synth.
		(void)deluge::gui::ui::openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false,
		                                /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
		                                /*kitGlobalFx=*/false, deluge::gui::ui::MenuNode::Dx);
	}

	renderUIsForOled();

	return clip;
}

void InstrumentClipMinder::displayOrLanguageChanged() {
	renderUIsForOled();
}

void InstrumentClipMinder::setLedStates() {
	OutputType outputType = getCurrentOutputType();

	indicator_leds::setLedState(IndicatorLED::SYNTH, outputType == OutputType::SYNTH);
	indicator_leds::setLedState(IndicatorLED::KIT, outputType == OutputType::KIT);
	indicator_leds::setLedState(IndicatorLED::MIDI, outputType == OutputType::MIDI_OUT);
	indicator_leds::setLedState(IndicatorLED::CV, outputType == OutputType::CV);

	InstrumentClip* clip = getCurrentInstrumentClip();

	bool in_automation_view = ((automation_is(getCurrentUI())) && !automation_in_note_editor());
	if (!in_automation_view) {
		// only light cross screen led up if you're in the automation view note editor or outside automation view
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, clip->wrapEditing);
	}

	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, clip->isScaleModeClip());
	indicator_leds::setLedState(IndicatorLED::BACK, false);

	playbackHandler.setLedStates();
}

void InstrumentClipMinder::focusRegained() {
	deluge::gui::shell_host::focus_knobs_on(getCurrentInstrumentClip());
}

ActionResult InstrumentClipMinder::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// If holding save button...
	if (currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON && on) {
		auto& screen = deluge::gui::shell_host::clip_screen();
		screen.end_hold();

		if (getCurrentOutputType() == OutputType::MIDI_OUT && (b == MOD_ENCODER_0 || b == MOD_ENCODER_1)) {
			(void)screen.open_midi_device_browser(true);
		}
		else if (b == X_ENC) {
			deluge::ui::scenes::services::show_pattern_refusal(
			    screen.open_pattern_save(getRootUI()->getAffectEntire()));
		}
		else if ((b == SYNTH && getCurrentOutputType() == OutputType::SYNTH)
		         || (b == KIT && getCurrentOutputType() == OutputType::KIT)
		         || (b == MIDI && getCurrentOutputType() == OutputType::MIDI_OUT)) {
			(void)screen.open_preset_save();
		}
	}

	// If holding load button...
	else if (currentUIMode == UI_MODE_HOLDING_LOAD_BUTTON && on) {
		auto& screen = deluge::gui::shell_host::clip_screen();
		if (getCurrentOutputType() == OutputType::MIDI_OUT && (b == MOD_ENCODER_0 || b == MOD_ENCODER_1)) {
			screen.end_hold();
			(void)screen.open_midi_device_browser(false);
		}
		else if (b == X_ENC) {
			screen.end_hold();
			// CROSS SCREEN held pastes without overwriting; SCALE held keeps the pattern's own scale.
			using deluge::ui::scenes::bind::PatternPaste;
			deluge::ui::scenes::services::show_pattern_refusal(screen.open_pattern_load(
			    Buttons::isButtonPressed(deluge::hid::button::CROSS_SCREEN_EDIT) ? PatternPaste::NoOverwrite
				: Buttons::isButtonPressed(deluge::hid::button::SCALE_MODE)      ? PatternPaste::NoScaling
				                                                                 : PatternPaste::Plain,
			    getRootUI()->getAffectEntire()));
		}
		else if (b == SYNTH || b == KIT || b == MIDI) {
			screen.end_hold();
			(void)screen.open_preset_load(b == SYNTH ? deluge::project::TrackKind::SYNTH
			                              : b == KIT ? deluge::project::TrackKind::KIT
			                                         : deluge::project::TrackKind::MIDI_OUT);
		}
	}

	// Select button, without shift
	else if (b == SELECT_ENC && !Buttons::isShiftButtonPressed()) {
		if (on && currentUIMode == UI_MODE_NONE) {
			(void)deluge::gui::shell_host::clip_screen().open_menu();
		}
	}

	// Affect-entire
	else if (b == AFFECT_ENTIRE) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (getCurrentOutputType() == OutputType::KIT) {

				getCurrentInstrumentClip()->affectEntire = !getCurrentInstrumentClip()->affectEntire;
				deluge::gui::shell_host::focus_knobs_on(getCurrentInstrumentClip());
			}
		}
	}

	// Back button to clear Clip
	else if (b == BACK && currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		if (on) {
			deluge::ui::scenes::services::show_clip_cleared(deluge::gui::shell_host::clip_screen().clear_clip());
		}
	}

	// Which-instrument-type buttons
	else if (b == SYNTH) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (Buttons::isButtonPressed(MOD7)) { // FM
				beginNewInstrumentAcquisition(OutputType::SYNTH, true);
			}
			else if (Buttons::isShiftButtonPressed()) {
				beginNewInstrumentAcquisition(OutputType::SYNTH);
			}
			else {
				changeOutputType(OutputType::SYNTH);
			}
		}
	}

	else if (b == MIDI) {
		if (on && currentUIMode == UI_MODE_NONE) {
			changeOutputType(OutputType::MIDI_OUT);
		}
	}

	else if (b == CV) {
		if (on && currentUIMode == UI_MODE_NONE) {
			changeOutputType(OutputType::CV);
		}
	}

	else {
		return ClipMinder::buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

bool InstrumentClipMinder::changeOutputType(OutputType newOutputType, deluge::storage::PresetConsumer consumer) {
	// setLedStates() is not run here: for Synth/Kit this bool means "dispatched", not "swapped", so it
	// would read the OLD output type. It runs from deluge::model::output_swaps::complete_change_output_type_for()'s
	// consumer arm instead, once the swap (if any) has actually happened.
	// A clip screen's minder: never the song view.
	return deluge::model::output_swaps::change_output_type(newOutputType, *getCurrentInstrumentClip(),
	                                                       /*do_blink=*/false, consumer, /*from_song_view=*/false);
}

deluge::base::notify::PopupToken InstrumentClipMinder::drawActualNoteCode(int16_t noteCode) {
	// If we're in Chords mode, don't display the note name because the Chord class will display the chord name
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip->onKeyboardScreen
	    && (clip->keyboardState.layout == deluge::project::KeyboardLayout::ChordLibrary
	        || clip->keyboardState.layout == deluge::project::KeyboardLayout::Chord)) {
		return 0;
	}

	char noteName[kNoteCodeStringBufferSize];
	int32_t isNatural = 1; // gets modified inside noteCodeToString to be 0 if sharp.
	noteCodeToString(noteCode, noteName, &isNatural, true, songSpelling());

	return deluge::base::notify::notice_popup(noteName, 0, false);
}

void InstrumentClipMinder::cycleThroughScales() {
	(void)deluge::edits::change_scale(*currentSong, deluge::edits::scale::CycleScale{});
	displayScaleName(currentSong->project.scale.key.scale_choice());
}

// Returns if the scale could be changed or not
bool InstrumentClipMinder::setScale(deluge::music::ScaleChoice newScale) {
	const Error error = deluge::edits::change_scale(*currentSong, deluge::edits::scale::SetPresetScale{newScale});
	if (error != Error::NONE) {
		(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_CANT_CHANGE_SCALE, 0, false);
		return false;
	}
	displayScaleName(newScale);
	return true;
}

void InstrumentClipMinder::displayScaleName(deluge::music::ScaleChoice scale) {
	// The registry's names are string literals, so the view's data is a terminated string.
	(void)deluge::base::notify::notice_popup(deluge::music::choice_name(deluge::music::built_in_scales(), scale).data(),
	                                         0, false);
}

void InstrumentClipMinder::displayCurrentScaleName() {
	displayScaleName(currentSong->project.scale.key.scale_choice());
}

// Returns whether currentClip is now active on Output / Instrument
bool InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible(ModelStack* modelStack) {
	bool clipIsActiveOnInstrument = (getCurrentInstrumentClip()->isActiveOnOutput());

	if (!clipIsActiveOnInstrument) {
		if (currentPlaybackMode->isOutputAvailable(getCurrentOutput())) {
			getCurrentOutput()->setActiveClip(modelStack->addTimelineCounter(getCurrentInstrumentClip()));
			clipIsActiveOnInstrument = true;
		}
	}

	return clipIsActiveOnInstrument;
}
