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

View view{};

View::View() = default;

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
