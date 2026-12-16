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

#include "gui/views/view.h"
#include "base/notify/dirty_set.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/views/instrument_clip_root.h"
#include "model/edits/param_address_for.h"
#include "model/fx/song_stutter.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_held.h"
#include "project/edit_keep_alive.h"

#include "board_controls.hpp"
#include "definitions_cxx.hpp"
#include "deluge/model/settings/runtime_feature_settings.h"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/pad_colour.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/edits/clip_edits.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "plugin/types/arp_rhythm.h"
#include "plugin/types/param.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/etl_string.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/note_editor_open.h"
#include "util/sound_menu_open.h"
#include <iterator>
#include <optional>
#include <printf/printf.h>

namespace params = deluge::modulation::params;
using namespace deluge;
using namespace gui;
using deluge::project::SessionMacro;
using deluge::project::SessionMacroKind;

View view{};

View::View() = default;

void View::notifyParamAutomationOccurred(const deluge::project::OwnerKey& owner, bool updateModLevels) {
	const uint8_t modLevels = updateModLevels ? kParamNoticeModLevels : 0;
	if (deluge::project::edit_keep_alive().owner() == owner) {
		paramAutomationNotice_.fetch_or(kParamNoticeKnobs | modLevels, std::memory_order_relaxed);
	}
	else if (deluge::gui::ui::soundMenuOwner() == owner) {
		paramAutomationNotice_.fetch_or(kParamNoticeSoundMenu | modLevels, std::memory_order_relaxed);
	}
}

void View::handleParamAutomationNotice() {
	const uint8_t notice = paramAutomationNotice_.exchange(0, std::memory_order_relaxed);
	if (notice == 0) {
		return;
	}
	// A change to the sound menu's params only counts while the menu is showing
	if ((notice & kParamNoticeKnobs) == 0 && !deluge::gui::ui::soundMenuOpen()) {
		return;
	}
	const bool updateModLevels = (notice & kParamNoticeModLevels) != 0;

	// If timer wasn't set yet, set it now
	if (!uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION)) {
		pendingParamAutomationUpdatesModLevels = updateModLevels;
		uiTimerManager.setTimer(TimerName::DISPLAY_AUTOMATION, 25);
	}
	else if (updateModLevels) {
		pendingParamAutomationUpdatesModLevels = true;
	}

	if (!uiTimerManager.isTimerSet(TimerName::SEND_MIDI_FEEDBACK_FOR_AUTOMATION)) {
		uiTimerManager.setTimer(TimerName::SEND_MIDI_FEEDBACK_FOR_AUTOMATION, 25);
	}
}

void View::sendMidiFollowFeedback(const deluge::bridge::LaneTarget& lane, int32_t knobPos) {
	sendMidiFollowFeedbackFor(lane.auto_param != nullptr ? lane.collection : nullptr, lane.param_id, knobPos, false);
}

void View::sendMidiFollowFeedback(ModelStackWithAutoParam* modelStackWithParam, int32_t knobPos, bool isAutomation) {
	const bool held = modelStackWithParam != nullptr && modelStackWithParam->autoParam != nullptr;
	sendMidiFollowFeedbackFor(held ? modelStackWithParam->paramCollection : nullptr,
	                          held ? modelStackWithParam->paramId : 0, knobPos, isAutomation);
}

void View::sendMidiFollowFeedbackFor(ParamCollection* collection, int32_t paramId, int32_t knobPos, bool isAutomation) {
	if (midiFollow.isFeedbackEnabled()) {
		// check if we're dealing with a clip context param (don't send feedback for song params)
		if (deluge::gui::shell_host::knobs_on_clip_context()) {
			if (collection != nullptr) {
				// in a global effectable's context only its own params are followed, elsewhere a sound's
				params::Kind kind = collection->getParamKind();
				const deluge::bridge::OwnerPlugin owner = midiFollow.isGlobalEffectableContext()
				                                              ? deluge::bridge::OwnerPlugin::GLOBAL_EFFECTABLE
				                                              : deluge::bridge::OwnerPlugin::INSTRUMENT;
				std::optional<deluge::project::ParamTarget> target =
				    kind == params::Kind::None ? std::nullopt : deluge::bridge::targetOf(owner, kind, paramId);
				std::optional<uint8_t> ccNumber = target ? midiFollow.ccOf(owner, *target) : std::nullopt;
				if (ccNumber) {
					midiFollow.sendCCForMidiFollowFeedback(*ccNumber, knobPos);
				}
			}
			else {
				midiFollow.sendCCWithoutModelStackForMidiFollowFeedback(isAutomation);
			}
		}
	}
}

// sets flag to let caller know if we are dealing with clip context
void View::displayAutomation() {
	if (pendingParamAutomationUpdatesModLevels) {
		deluge::gui::ui::root_knobs::refresh_indicators();
	}
	// The open menu may show the value the automation, a gold knob or a MIDI CC just moved.
	deluge::gui::ui::readSoundMenuValueAgain();
}

void View::displayOutputName(Output* output, bool doBlink, Clip* clip) {
	int32_t channel{0}, channelSuffix{0};
	bool editedByUser = true;
	if (output->type != OutputType::AUDIO) {
		Instrument* instrument = (Instrument*)output;
		editedByUser = !instrument->mightExistOnCard;
		switch (output->type) {
		case OutputType::MIDI_OUT:
			channelSuffix = ((MIDIInstrument*)instrument)->channelSuffix;
			// No break

		case OutputType::CV:
			channel = ((NonAudioInstrument*)instrument)->getChannel();
			break;

		// explicit fallthrough cases
		case OutputType::SYNTH:
		case OutputType::KIT:
		case OutputType::AUDIO:
		case OutputType::NONE:;
		}
	}
	else {
		channel = static_cast<int32_t>(((AudioOutput*)output)->mode);
	}

	drawOutputNameFromDetails(output->type, channel, channelSuffix, output->name.c_str(), output->name.empty(),
	                          editedByUser, doBlink, clip);
	deluge::hid::display::OLED::markChanged();
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
void View::drawOutputNameFromDetails(OutputType outputType, int32_t channel, int32_t channelSuffix, char const* name,
                                     bool isNameEmpty, bool editedByUser, bool doBlink, Clip* clip) {
	if (doBlink) {
		using namespace indicator_leds;
		LED led;

		if (outputType == OutputType::SYNTH) {
			led = LED::SYNTH;
		}
		else {
			setLedState(LED::SYNTH, false);
		}

		if (outputType == OutputType::KIT) {
			led = LED::KIT;
		}
		else {
			setLedState(LED::KIT, false);
		}

		if (outputType == OutputType::MIDI_OUT) {
			led = LED::MIDI;
		}
		else {
			setLedState(LED::MIDI, false);
		}

		if (outputType == OutputType::CV) {
			led = LED::CV;
		}
		else {
			setLedState(LED::CV, false);
		}

		bool isGridView = (getCurrentUI() == &sessionView
		                   && currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid);

		if (outputType != OutputType::AUDIO) {
			blinkLed(led);
		}

		InstrumentClip* clip = nullptr;
		if (clip && clip->type == ClipType::INSTRUMENT) {
			clip = (InstrumentClip*)clip;
		}

		setLedState(LED::KEYBOARD, (clip && clip->onKeyboardScreen));
		setLedState(LED::SCALE_MODE, (clip && clip->inScaleMode && clip->output->type != OutputType::KIT));
		setLedState(LED::CROSS_SCREEN_EDIT, (clip && clip->wrapEditing));
	}

	// hook to render display for OLED and 7SEG when in Automation View
	if (automation_is(getCurrentUI()) && !isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		automation_redraw_screen(true);
		return;
	}

	{
		deluge::hid::display::oled_canvas::Canvas& canvas = hid::display::OLED::main;
		hid::display::OLED::clearMainImage();

		char const* outputTypeText = getOutputTypeName(outputType, channel);

#if OLED_MAIN_HEIGHT_PIXELS == 64
		int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 12;
#else
		int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 3;
#endif
		canvas.drawStringCentred(outputTypeText, yPos, kTextSpacingX, kTextSpacingY);
	}

	char buffer[12];
	char const* nameToDraw = nullptr;

	if (!isNameEmpty) {
		{
			nameToDraw = name;
oledDrawString:
			deluge::hid::display::oled_canvas::Canvas& canvas = hid::display::OLED::main;
#if OLED_MAIN_HEIGHT_PIXELS == 64
			int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 30;
#else
			int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 17;
#endif

			int32_t stringLengthPixels = canvas.getStringWidthInPixels(nameToDraw, kTextTitleSizeY);

			if (stringLengthPixels <= OLED_MAIN_WIDTH_PIXELS) {
				canvas.drawStringCentred(nameToDraw, yPos, kTextTitleSpacingX, kTextTitleSizeY);
			}
			else {
				canvas.drawString(nameToDraw, 0, yPos, kTextTitleSpacingX, kTextTitleSizeY);
				deluge::hid::display::OLED::setupSideScroller(0, nameToDraw, 0, OLED_MAIN_WIDTH_PIXELS, yPos,
				                                              yPos + kTextTitleSizeY, kTextTitleSpacingX,
				                                              kTextTitleSizeY, false);
			}

			if (clip) {
				// "SECTION NN" is 10, "NN: " is 3 => 10 over current name is always enough.
				std::string info;
				if (clip->name.empty()) {
					info.append("Section ");
					info += deluge::string::fromInt(clip->section() + 1);
				}
				else {
					info += deluge::string::fromInt(clip->section() + 1);
					info.append(": ");
					info.append(clip->name.c_str());
				}
				yPos = yPos + 14;
				canvas.drawStringCentred(info.data(), yPos, kTextSpacingX, kTextSpacingY);
				deluge::hid::display::OLED::setupSideScroller(1, info.data(), 0, OLED_MAIN_WIDTH_PIXELS, yPos,
				                                              yPos + kTextSpacingY, kTextSpacingX, kTextSpacingY,
				                                              false);
			}
		}
	}
	else if (outputType == OutputType::MIDI_OUT) {
		{
			if (channel < 16) {
				slotToString(channel + 1, channelSuffix, buffer, 1);
				goto oledOutputBuffer;
			}
			else if (channel == MIDI_CHANNEL_MPE_LOWER_ZONE || channel == MIDI_CHANNEL_MPE_UPPER_ZONE) {
				nameToDraw = (channel == MIDI_CHANNEL_MPE_LOWER_ZONE) ? "Lower" : "Upper";
				goto oledDrawString;
			}
			else {
				nameToDraw = "Transpose";
				goto oledDrawString;
			}
		}
	}
	else if (outputType == OutputType::CV) {
		{
			if (channel < both) {
				intToString(channel + 1, buffer);
			}
			else {
				sprintf(buffer, "1 and 2");
			}
oledOutputBuffer:
			nameToDraw = buffer;
			goto oledDrawString;
		}
	}
}
#pragma GCC diagnostic pop

void View::navigateThroughAudioOutputsForAudioClip(int32_t offset, AudioClip* clip, bool doBlink) {

	AudioEngine::logAction("navigateThroughPresets");

	if (currentUIMode != UI_MODE_NONE && currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		return;
	}

	// Work out availabilityRequirement. But we don't in this case need to think about whether the Output can be
	// "replaced" - that's for InstrumentClips
	Availability availabilityRequirement;
	currentSong->shouldOldOutputBeReplaced(clip, &availabilityRequirement);

	if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_HAS_INSTANCES_IN_ARRANGER));
		return;
	}

	Output* newOutput = currentSong->getNextAudioOutput(offset, clip->output, availabilityRequirement);

	if (newOutput != clip->output && clip->getCurrentlyRecordingLinearly()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_IS_RECORDING));
		return; // its track's input feeds it
	}
	if (newOutput != clip->output) {
		// One undo step per turn: the clip's track is the records'; the clips stage moves it, its params with it
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetClipTrack move{deluge::project::ClipId{clip->id()},
		                                 deluge::project::TrackId{newOutput->id().value_or(0)}};
		(void)deluge::edits::apply(ctx, move,
		                           deluge::edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                                      .addition = ActionAddition::NOT_ALLOWED,
		                                                      .break_history_without_step = true});
		newOutput = clip->output; // where it is: a refused move leaves it on its track
	}

	displayOutputName(newOutput, doBlink);

	deluge::gui::shell_host::focus_knobs_on(clip); // Necessary? Does ParamManager get moved over too?
}

void View::navigateThroughPresetsForInstrumentClip(int32_t offset, ModelStackWithTimelineCounter* modelStack,
                                                   bool doBlink) {

	AudioEngine::logAction("navigateThroughPresets");

	if (currentUIMode != UI_MODE_NONE && currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		return;
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	OutputType outputType = clip->output->type;

	modelStack->song->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E057", "H057");

	// MIDI/CV read no card -- run them inline so this stays fully synchronous for
	// those types. Only Synth/Kit reaches the directory.
	if (outputType == OutputType::MIDI_OUT || outputType == OutputType::CV) {
		completeNavigateThroughPresetsForInstrumentClip(offset, clip, doBlink);
		return;
	}

	deluge::storage::PresetRequest request{
	    .consumer = deluge::storage::PresetConsumer::ViewNavigateClipPreset,
	    .outputType = outputType,
	    .offset = offset,
	    .doBlink = doBlink,
	    .oldInstrument = (Instrument*)clip->output,
	    .clip = clip,
	};
	// A dropped gesture leaves the clip on the preset it already had; nothing to undo, and the next
	// encoder tick dispatches again. See PresetAcquirer::dispatch()'s doc.
	(void)deluge::gui::presetAcquirer.dispatch(request);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed, with `acquired` set;
// MIDI/CV are called inline with it null.
void View::completeNavigateThroughPresetsForInstrumentClip(int32_t offset, InstrumentClip* clip, bool doBlink,
                                                           const deluge::storage::AcquireResult* acquired) {
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

	OutputType outputType = clip->output->type;

	// Work out availabilityRequirement. This can't change as presets are navigated through... I don't think?
	Availability availabilityRequirement;
	bool oldInstrumentCanBeReplaced = modelStack->song->shouldOldOutputBeReplaced(clip, &availabilityRequirement);

	bool shouldReplaceWholeInstrument;

	Instrument* newInstrument;
	Instrument* oldInstrument = (Instrument*)clip->output;

	// If we're in MIDI or CV mode, easy - just change the channel
	if (outputType == OutputType::MIDI_OUT || outputType == OutputType::CV) {

		NonAudioInstrument* oldNonAudioInstrument = (NonAudioInstrument*)oldInstrument;
		int32_t newChannel = oldNonAudioInstrument->getChannel();
		int32_t newChannelSuffix;
		if (outputType == OutputType::MIDI_OUT) {
			newChannelSuffix = ((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix;
		}

		// TODO: the contents of these badly wants to be replaced with how I did it in changeOutputType()!

		// CV
		if (outputType == OutputType::CV) {
			while (true) {
				auto oldChannel = newChannel;
				newChannel = CVInstrument::navigateChannels(newChannel, offset);
				int channelToSearch = newChannel;
				if (newChannel == CVInstrumentMode::both) {
					// in this case we just need to make sure the one were not about to give up is free
					// there probably should be a gatekeeper managing the cv/gate resources but that's a lot to
					// change and this doesn't matter much
					channelToSearch = oldNonAudioInstrument->getChannel() == 0 ? 1 : 0;
				}
				if (newChannel == oldNonAudioInstrument->getChannel()) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_UNUSED_CHANNELS));
					return;
				}

				if (availabilityRequirement == Availability::ANY) {
					break;
				}
				// check if we can move this clip to another instrument that has a vacant spot in this section
				else if (availabilityRequirement == Availability::INSTRUMENT_AVAILABLE_IN_SESSION) {
					if (!modelStack->song->doesNonAudioSlotHaveActiveClipInSession(outputType, channelToSearch)) {
						break;
					}
				}
				// or if we want to move the whole instrument over
				else if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
					if (oldChannel == both && oldInstrumentCanBeReplaced) {
						// both blocks 1 and 2 but we're about to give one up, so that means it's available
						break;
					}
					// in this case we're replacing the whole instrument so same logic applies as above,
					if (!modelStack->song->getInstrumentFromPresetSlot(outputType, channelToSearch, -1, nullptr,
					                                                   nullptr, false)) {
						break;
					}
				}
			}
		}

		// Or MIDI
		else {

			int32_t oldChannel = newChannel;

			if (oldInstrumentCanBeReplaced) {
				oldNonAudioInstrument->setChannel(-1); // Get it out of the way
			}

			while (true) {
				// Use ±1 step regardless of encoder acceleration so channel-wrap logic stays correct.
				int32_t step = (offset > 0) ? 1 : -1;
				newChannelSuffix += step;

				// Turned left
				if (offset < 0) {
					if (newChannelSuffix < -1) {
						newChannel = (newChannel + step);
						if (newChannel < 0) {
							newChannel = IS_A_DEST + NUM_INTERNAL_DESTS;
						}
						else if (newChannel > MIDI_CHANNEL_MPE_UPPER_ZONE && newChannel <= IS_A_DEST) {
							newChannel = MIDI_CHANNEL_MPE_UPPER_ZONE;
						}
						newChannelSuffix = modelStack->song->getMaxMIDIChannelSuffix(newChannel);
					}
				}

				// Turned right
				else {

					if (newChannelSuffix >= 26
					    || newChannelSuffix > modelStack->song->getMaxMIDIChannelSuffix(newChannel)) {
						newChannel = (newChannel + step);
						if (newChannel > MIDI_CHANNEL_MPE_UPPER_ZONE && newChannel <= IS_A_DEST) {
							newChannel = IS_A_DEST + 1;
						}
						else if (newChannel > IS_A_DEST + NUM_INTERNAL_DESTS) {
							newChannel = 0;
						}
						newChannelSuffix = -1;
					}
				}

				if (newChannel == oldChannel
				    && newChannelSuffix == ((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix) {
					oldNonAudioInstrument->setChannel(oldChannel); // Put it back
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_UNUSED_CHANNELS));
					return;
				}

				if (availabilityRequirement == Availability::ANY) {
					break;
				}
				else if (availabilityRequirement == Availability::INSTRUMENT_AVAILABLE_IN_SESSION) {
					if (!modelStack->song->doesNonAudioSlotHaveClipInSession(outputType, newChannel,
					                                                         newChannelSuffix)) {
						break;
					}
				}
				else if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
					if (!modelStack->song->getInstrumentFromPresetSlot(outputType, newChannel, newChannelSuffix,
					                                                   nullptr, nullptr, false)) {
						break;
					}
				}
			}

			oldNonAudioInstrument->setChannel(oldChannel); // Put it back
		}

		newInstrument = modelStack->song->getInstrumentFromPresetSlot(outputType, newChannel, newChannelSuffix, nullptr,
		                                                              nullptr, false);
		// this can happen specifically with cv to handle channels 1+2 together
		if (newInstrument == oldInstrument) {
			newInstrument = nullptr;
		}

		shouldReplaceWholeInstrument = (oldInstrumentCanBeReplaced && !newInstrument);

		// If we want to "replace" the old Instrument, we can instead sneakily just modify its channel
		if (shouldReplaceWholeInstrument) {
			if (playbackHandler.isEitherClockActive()) {
				clip->output->getActiveClip()->expectNoFurtherTicks(modelStack->song);
			}

			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			memcpy(modelStackMemory, modelStack, sizeof(ModelStack));

			clip->output->stopAnyAuditioning((ModelStack*)modelStackMemory);

			// Because these are just MIDI / CV instruments and we're changing them for all Clips, we can just change
			// the existing Instrument object!
			deluge::edits::trackSettingFor(*oldNonAudioInstrument, "channel",
			                               deluge::serialization::Value::makeNumber(newChannel));
			if (outputType == OutputType::MIDI_OUT) {
				deluge::edits::trackSettingFor(*oldNonAudioInstrument, "channelSuffix",
				                               deluge::serialization::Value::makeNumber(newChannelSuffix));
			}

			newInstrument = oldNonAudioInstrument;
		}

		// Otherwise...
		else {

			bool instrumentAlreadyInSong = (newInstrument != nullptr);

			// If an Instrument doesn't yet exist for the new channel we're gonna use...
			if (!newInstrument) {
				if (outputType == OutputType::MIDI_OUT) {
					newInstrument = modelStack->song->grabHibernatingMIDIInstrument(newChannel, newChannelSuffix);
					if (newInstrument) {
						goto gotAnInstrument;
					}
				}
				newInstrument = StorageManager::createNewNonAudioInstrument(outputType, newChannel, newChannelSuffix);
				if (!newInstrument) {
					display->displayError(Error::INSUFFICIENT_RAM);
					return;
				}

				// We just allocated a brand new Instrument in RAM. If MIDI, copy knob assignments from old Instrument
				if (outputType == OutputType::MIDI_OUT) {
					MIDIInstrument* newMIDIInstrument = (MIDIInstrument*)newInstrument;
					MIDIInstrument* oldMIDIInstrument = (MIDIInstrument*)clip->output;
					newMIDIInstrument->copyModKnobCCsFrom(*oldMIDIInstrument);
				}

				// And, we'd better copy the default velocity too
				newInstrument->setDefaultVelocity(oldNonAudioInstrument->defaultVelocity);
			}
gotAnInstrument:

			Error error = clip->changeInstrument(modelStack, newInstrument, nullptr,
			                                     InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED, nullptr, true);
			// TODO: deal with errors

			if (!instrumentAlreadyInSong) {
				modelStack->song->addOutput(newInstrument);
			}
		}

		displayOutputName(newInstrument, doBlink, clip);

		// Special case: when it is a saved MIDI preset (with a name), then we need to show the channel in a popup, as
		// the name will print over the midi channel and we can't see it while changing it
		if (outputType == OutputType::MIDI_OUT && newInstrument->name.size() > 0) {
			char buffer[12];
			if (newChannel < 16) {
				slotToString(newChannel + 1, newChannelSuffix, buffer, 1);
			}
			else if (newChannel == MIDI_CHANNEL_MPE_LOWER_ZONE || newChannel == MIDI_CHANNEL_MPE_UPPER_ZONE) {
				strcpy(buffer, (newChannel == MIDI_CHANNEL_MPE_LOWER_ZONE) ? "Lower" : "Upper");
			}
			else {
				strcpy(buffer, "Transpose");
			}
			display->popupTextTemporary(buffer);
		}
	}

	// Or if we're on a Kit or Synth...
	else {

		// Acquired by InstrumentLoad: walked and loaded on this tier.
		if (acquired == nullptr) {
			return;
		}
		if (acquired->error == Error::NO_ERROR_BUT_GET_OUT) {
getOut:
			display->removeWorkingAnimation();
			return;
		}
		if (acquired->error != Error::NONE) {
			display->displayError(acquired->error);
			goto getOut;
		}

		newInstrument = acquired->instrument;
		bool instrumentAlreadyInSong = acquired->alreadyInSong;
		if (acquired->wasHibernating) {
			modelStack->song->removeInstrumentFromHibernationList(newInstrument);
		}

		// For Kits, ensure that every SoundDrum has a ParamManager somewhere
#if ALPHA_OR_BETA_VERSION
		if (newInstrument->type == OutputType::KIT) {
			Kit* kit = (Kit*)newInstrument;
			for (Drum* thisDrum : kit->drums()) {
				if (thisDrum->type == DrumType::SOUND) {
					SoundDrum* soundDrum = (SoundDrum*)thisDrum;
					if (!deluge::bridge::held_params(soundDrum, NULL)) { // If no backedUpParamManager...
						if (!modelStack->song->findParamManagerForDrum(
						        kit, soundDrum)) { // If no ParamManager with a NoteRow somewhere...

							if (acquired->loadedFromFile) {
								FREEZE_WITH_ERROR("E103");
							}
							else if (instrumentAlreadyInSong) {
								FREEZE_WITH_ERROR("E104");
							}
							else {
								// Sven got - very rare! This means Kit was hibernating, I guess.
								FREEZE_WITH_ERROR("E105");
							}
						}
					}
				}
			}
		}
#endif

		shouldReplaceWholeInstrument = (oldInstrumentCanBeReplaced && !instrumentAlreadyInSong);

		// If swapping whole Instrument...
		if (shouldReplaceWholeInstrument) {

			// We know the Instrument hasn't been added to the Song, and this call will do it
			modelStack->song->replaceInstrument(oldInstrument, newInstrument);
		}

		// Otherwise, just changeInstrument() for this one Clip
		else {

			// If that Instrument wasn't already in use in the Song, copy default velocity over
			newInstrument->setDefaultVelocity(oldInstrument->defaultVelocity);

			// If we're here, we know the Clip is not playing in the arranger (and doesn't even have an instance in
			// there)

			Error error = clip->changeInstrument(modelStack, newInstrument, nullptr,
			                                     InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED, nullptr, true);
			// TODO: deal with errors!

			if (!instrumentAlreadyInSong) {
				modelStack->song->addOutput(newInstrument);
			}
		}

		// Kit-specific stuff
		if (outputType == OutputType::KIT) {
			clip->ensureScrollWithinKitBounds();
			((Kit*)newInstrument)->select_drum(nullptr);
		}

		RootUI* rootUI = getRootUI();
		if (instrumentClipIs(rootUI) || automation_is(rootUI)) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);

			uiNeedsRendering(rootUI);
		}

		display->removeLoadingAnimation();
	}

	instrumentChanged(modelStack, newInstrument);

	modelStack->song->ensureAllInstrumentsHaveAClipOrBackedUpParamManager(
	    "E058",
	    "H058"); // I got this during limited-RAM testing. Maybe there wasn't enough RAM to create the ParamManager or
	             // store its backup?
}

// Returns whether success
bool View::changeOutputType(OutputType newOutputType, ModelStackWithTimelineCounter* modelStack, bool doBlink,
                            deluge::storage::PresetConsumer consumer) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	OutputType oldOutputType = clip->output->type;
	if (oldOutputType == newOutputType) {
		return false;
	}

	// don't allow clip type change if clip is not empty
	// only impose this restriction if switching to/from kit clip
	if (((oldOutputType == OutputType::KIT) || (newOutputType == OutputType::KIT))
	    && (!clip->isEmpty() || !clip->output->isEmpty())) {
		return false;
	}

	// MIDI/CV read no card -- run them inline so the gesture's bool is still a
	// real answer for those types. Only Synth/Kit reaches the directory. Routed through the SAME
	// per-consumer completion the dispatched arm below uses, so a caller's redraw/LED tail runs from
	// exactly one place regardless of which arm actually ran -- never from here directly, or it would
	// run a second time when a future caller's completion also runs it (see completeChangeOutputTypeFor()).
	if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
		return completeChangeOutputTypeFor(consumer, newOutputType, clip, doBlink);
	}

	deluge::storage::PresetRequest request{
	    .consumer = consumer,
	    .outputType = newOutputType,
	    .availability = Availability::ANY,
	    .doBlink = doBlink,
	    .oldInstrument = (Instrument*)clip->output,
	    .clip = clip,
	};
	// The acquisition may still fail once it runs; the gesture itself was accepted, so report
	// success here and let the completion surface any error, exactly as goIntoFolder() does.
	return deluge::gui::presetAcquirer.dispatch(request);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed; MIDI/CV inline.
// InstrumentClip::changeOutputType() does its own branch on output type. Core swap + View-level redraw
// only -- no caller-specific tail; see completeChangeOutputTypeFor() for those.
bool View::completeChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
                                    const deluge::storage::AcquireResult* acquired) {
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

	Instrument* newInstrument = (acquired != nullptr)
	                                ? clip->applyChangeOutputType(modelStack, newOutputType, *acquired)
	                                : clip->changeOutputType(modelStack, newOutputType);
	if (!newInstrument) {
		return false;
	}

	// Do a redraw. Obviously the Clip is the same
	deluge::gui::shell_host::focus_knobs_on(clip);
	displayOutputName(newInstrument, doBlink, clip);

	return true;
}

// The router changeOutputType() uses for BOTH its arms (see the doc above the MIDI/CV branch): each
// consumer's completion runs completeChangeOutputType() as its first step, then whatever redraw/LED
// tail its own caller needs. changeOutputType()'s bool return is not safe to gate that tail on: the
// Synth/Kit arm can return `true` for a DISPATCHED (not yet complete) acquisition. Distinct
// consumers, distinct completions, on purpose: guessing a single shared "refresh" from whatever UI
// happens to be current at completion time is exactly how this class of regression happens (three
// different callers, three different tails).
bool View::completeChangeOutputTypeFor(deluge::storage::PresetConsumer consumer, OutputType newOutputType,
                                       InstrumentClip* clip, bool doBlink,
                                       const deluge::storage::AcquireResult* acquired) {
	using deluge::storage::PresetConsumer;
	// Exhaustive, deliberately no `default:` -- a `default:` here would silently route any consumer a
	// future task adds into the clip view's tail instead of failing to build, which is precisely
	// the failure this switch exists to prevent.
	switch (consumer) {
	case PresetConsumer::ViewChangeType:
		// The clip view's output-type gestures -- the KIT/SYNTH and MIDI/CV buttons on the instrument clip
		// view and the automation view. Runs the full tail: InstrumentClipMinder's LEDs, plus recolour +
		// repaint.
		return instrumentClipCompleteChangeOutputType(newOutputType, clip, doBlink, acquired);
	case PresetConsumer::ViewChangeTypeMinder: {
		// InstrumentClipMinder::changeOutputType() reached DIRECTLY, with no clip view tail -- today only
		// the keyboard's own MIDI/CV buttons. The clip view's recolour/repaint never ran for this path --
		// only the LEDs did.
		bool success = completeChangeOutputType(newOutputType, clip, doBlink, acquired);
		if (success) {
			// InstrumentClipMinder::setLedStates() reads only global state (getCurrentOutputType(),
			// getCurrentInstrumentClip(), getCurrentUI()), never `this`, so the clip screen's minder runs it
			// whichever view hosts the clip.
			instrumentClipMinder().InstrumentClipMinder::setLedStates();
		}
		return success;
	}
	case PresetConsumer::KeyboardChangeType: {
		// KeyboardScreen's own KIT/SYNTH buttons with neither shift nor FM held. Identical to
		// ViewChangeType -- the clip view's full tail -- PLUS the
		// keyboard layout refresh. Its own consumer rather than a flag on ViewChangeType, because
		// every other caller of that arm has no keyboard layout to refresh and must not get one.
		bool success = instrumentClipCompleteChangeOutputType(newOutputType, clip, doBlink, acquired);
		// Gated on the clip still being current, exactly as the KeyboardNewInstrument arm is: unlike
		// the LED/redraw tail beside it, selectLayout() both READS and WRITES per-clip model state
		// (keyboardState.layout) through getCurrentInstrumentClip(). `clip` already survived
		// PresetAcquirer's follow-up's liveness guard; comparing it against what is current NOW is what
		// makes the write land on the clip the gesture was made on, rather than on whichever clip the
		// user moved to while the swap was in flight.
		if (success && getCurrentInstrumentClip() == clip) {
			keyboardLayoutRefresh();
		}
		return success;
	}
	case PresetConsumer::SessionRowsChangeType: {
		const bool success = view.completeChangeOutputType(newOutputType, clip, doBlink, acquired);
		sessionRequestRendering(&sessionView); // the row with the clip, wherever it is now
		return success;
	}
	case PresetConsumer::ArrangerNewInstrument:
	case PresetConsumer::ArrangerChangeType:
	case PresetConsumer::ArrangerNavigate:
	case PresetConsumer::SessionChangeType:
	case PresetConsumer::SessionNavigate:
	case PresetConsumer::SessionNewTrack:
	case PresetConsumer::SessionNewTrackGrid:
	case PresetConsumer::SessionNewTrackClone:
	case PresetConsumer::ViewNavigateClipPreset:
	case PresetConsumer::BlankSongPreset:
	case PresetConsumer::MinderNewInstrument:
	case PresetConsumer::ViewNewInstrument:
	case PresetConsumer::KeyboardNewInstrument:
		// Not a changeOutputType() consumer -- listed explicitly, never folded into a `default:`, so
		// -Werror=switch keeps flagging every PresetConsumer this router does not yet know how to
		// route. changeOutputType() itself never passes any of these; reached only if a future caller
		// misuses the `consumer` parameter, in which case falling back to the core swap with no extra
		// tail is the safe choice.
		return completeChangeOutputType(newOutputType, clip, doBlink, acquired);
	}
	FREEZE_WITH_ERROR("VCTC"); // Unreachable: the switch above is exhaustive over PresetConsumer.
	return false;
}

void View::instrumentChanged(ModelStackWithTimelineCounter* modelStack, Instrument* newInstrument) {

	((Clip*)modelStack->getTimelineCounter())->outputChanged(modelStack, newInstrument);
	// Do a redraw. Obviously the Clip is the same
	deluge::gui::shell_host::focus_knobs_on(modelStack->getTimelineCounter());

	if (newInstrument != nullptr) {
		keyboardInstrumentChanged(newInstrument);
	}
}

namespace {
/// The clip a session macro names, or nullptr if it names none the song holds.
Clip* macroClip(const SessionMacro& m) {
	return m.clip_id ? currentSong->clipForId(*m.clip_id) : nullptr;
}
/// The output a session macro names, or nullptr if it names none the song holds.
Output* macroOutput(const SessionMacro& m) {
	return m.output_id ? currentSong->outputForId(*m.output_id) : nullptr;
}
} // namespace

void View::activateMacro(uint32_t y) {
	if (y > 8) {
		return;
	}

	SessionMacro& m = currentSong->project.arrangement.session_macros[y];
	switch (m.kind) {
	case SessionMacroKind::CLIP_LAUNCH: {
		Clip* clip = macroClip(m);
		if (clip == nullptr) {
			break;
		}
		if (Buttons::isButtonPressed(deluge::hid::button::AFFECT_ENTIRE)) {
			if (getCurrentClip() != clip) {
				sessionTransitionToViewForClip(clip);
			}
		}
		else {
			session.apply({.kind = deluge::playback::LaunchCommand::Kind::TOGGLE,
			               .clip = deluge::project::ClipId{clip->id()},
			               .immediate = Buttons::isShiftButtonPressed(),
			               .button_latency = kInternalButtonPressLatency});
		}
		break;
	}

	case SessionMacroKind::OUTPUT_CYCLE: {
		Clip* nextClip = findNextClipForOutput(macroOutput(m));
		if (nextClip) {
			session.apply({.kind = deluge::playback::LaunchCommand::Kind::TOGGLE,
			               .clip = deluge::project::ClipId{nextClip->id()},
			               .immediate = Buttons::isShiftButtonPressed(),
			               .button_latency = kInternalButtonPressLatency});
		}
		break;
	}

	case SessionMacroKind::SECTION:
		session.armSection(m.section, kInternalButtonPressLatency);
		break;

	default:
		break;
	}
}

Clip* View::findNextClipForOutput(Output* output) {
	int last_active = -1;
	for (int i = 0; i < std::ssize(currentSong->live.clips.session_clips); i++) {
		Clip* clip = currentSong->live.clips.session_clips[i];
		if (clip->output == output) {
			if (last_active == -1) {
				if (clip->activeIfNoSolo) {
					last_active = i;
				}
			}
			else {
				return clip;
			}
		}
	}

	if (last_active == -1) {
		last_active = std::ssize(currentSong->live.clips.session_clips);
	}

	// might need to cycle around to find the next clip
	for (int i = 0; i < last_active; i++) {
		Clip* clip = currentSong->live.clips.session_clips[i];
		if (clip->output == output) {
			return clip;
		}
	}

	return nullptr;
}

/*
alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
ModelStackWithThreeMainThings* modelStack = setupModelStack(modelStackMemory);
*/
