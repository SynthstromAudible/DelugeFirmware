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

// MIDI notes, CCs and program changes offered to the commands they're learned to: the global commands, sections'
// launches and clips' mutes. Apart from the rest of the playback handler, so that the host tests build and run it.
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "util/misc.h"

GlobalMIDICommand pendingGlobalMIDICommand = GlobalMIDICommand::NONE; // -1 means none
int32_t pendingGlobalMIDICommandNumClustersWritten;

static bool matchesTransposeChannel(MIDICable& cable, int32_t channel) {
	auto& input = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)];
	if (channel < 16
	    && (input.channelOrZone == MIDI_CHANNEL_MPE_LOWER_ZONE || input.channelOrZone == MIDI_CHANNEL_MPE_UPPER_ZONE)) {
		return input.checkMatch(&cable, channel) != MIDIMatchType::NO_MATCH;
	}
	// Exact matching also preserves CC and program-change assignments saved by the old command menu.
	return input.equalsChannelOrZone(&cable, channel);
}

// Returns whether the message has been used up by a command
bool PlaybackHandler::tryGlobalMIDICommands(MIDICable& cable, int32_t channel, int32_t note) {

	bool foundAnything = false;

	for (int32_t c = 0; c < kNumGlobalMIDICommands; c++) {
		GlobalMIDICommand command = static_cast<GlobalMIDICommand>(c);

		if (command == GlobalMIDICommand::TRANSPOSE && matchesTransposeChannel(cable, channel)) {
			foundAnything = true;
			MIDITranspose::doTranspose(true, note);
		}

		else if (midiEngine.globalMIDICommands[c].equalsNoteOrCC(&cable, channel, note)) {
			switch (command) {
			case GlobalMIDICommand::PLAYBACK_RESTART:
				if (recording != RecordingMode::ARRANGEMENT) {
					forceResetPlayPos(currentSong, true);
				}
				break;

			case GlobalMIDICommand::PLAY:
				playButtonPressed(kMIDIKeyInputLatency);
				break;

			case GlobalMIDICommand::RECORD:
				recordButtonPressed();
				break;

			case GlobalMIDICommand::LOOP:
			case GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING:
			case GlobalMIDICommand::LOOP_TAKE:
			case GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING_TAKE:
				tryLoopCommand(command);
				break;

			case GlobalMIDICommand::REDO:
			case GlobalMIDICommand::UNDO:
				if (actionLogger.allowedToDoReversion()) {
					// We're going to "pend" it rather than do it right now in any case.
					// Firstly, we don't want to do it while we may be in some card access routine - e.g. by a
					// SampleRecorder. Secondly, reversion can take a lot of time, and may want to call the audio
					// routine - which is locked cos we're in it!
					pendingGlobalMIDICommand = command;
					pendingGlobalMIDICommandNumClustersWritten = 0;
				}
				break;

			case GlobalMIDICommand::FILL:
				currentSong->changeFillMode(true);
				break;

			case GlobalMIDICommand::NEXT_SONG:
				currentSong->loadNextSong();
				break;

			case GlobalMIDICommand::SHIFT:
				Buttons::commandToggleShift(true);
				indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
				break;

			// case GlobalMIDICommand::TAP:
			default:
				if (getCurrentUI() == getRootUI()) {
					if (currentUIMode == UI_MODE_NONE) {
						tapTempoButtonPress(true);
					}
				}
				break;
			}

			foundAnything = true;
		}
	}

	return foundAnything;
}

// Returns whether the message has been used up by a note-off command
bool PlaybackHandler::tryGlobalMIDICommandsOff(MIDICable& cable, int32_t channel, int32_t note) {

	bool foundAnything = false;

	if (matchesTransposeChannel(cable, channel)) {
		MIDITranspose::doTranspose(false, note);
		foundAnything = true;
	}
	// Check for FILL command at index [8]
	else if (midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::FILL)].equalsNoteOrCC(&cable, channel,
	                                                                                                    note)) {
		currentSong->changeFillMode(false);
		foundAnything = true;
	}
	else if (midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::SHIFT)].equalsNoteOrCC(
	             &cable, channel, note)) {
		Buttons::commandToggleShift(false);
		indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
		foundAnything = true;
	}

	return foundAnything;
}

bool PlaybackHandler::offerNoteToLearnedThings(MIDICable& cable, bool on, int32_t channel, int32_t note) {

	// Otherwise, enact the relevant MIDI command, if it can be found

	bool foundAnything = false;

	// Check global function commands - Off variant checks note off for momentary commands
	if (on) {
		foundAnything = tryGlobalMIDICommands(cable, channel, note);
	}
	else {
		foundAnything = tryGlobalMIDICommandsOff(cable, channel, note);
	}

	// Go through all sections
	for (int32_t s = 0; s < kMaxNumSections; s++) {
		if (currentSong->sections[s].launchMIDICommand.equalsNoteOrCC(&cable, channel, note)) {
			if (on) {
				if (arrangement.hasPlaybackActive()) {
					switchToSession();
				}
				session.armSection(s, kMIDIKeyInputLatency);
			}
			foundAnything = true;
		}
	}

	// Go through all Clips in session only
	for (int32_t c = currentSong->sessionClips.getNumElements() - 1; c >= 0; c--) {
		Clip* clip = currentSong->sessionClips.getClipAtIndex(c);

		// Mute action on Clip?
		if (clip->muteMIDICommand.equalsNoteOrCC(&cable, channel, note)) {
			if (on) {

				if (arrangement.hasPlaybackActive()) {
					switchToSession();
				}

				// Beware - calling this might insert or delete a Clip!
				session.toggleClipStatus(clip, &c, Buttons::isShiftButtonPressed(), kMIDIKeyInputLatency);

				// use root UI in case this is called from performance view
				sessionView.requestRendering(getRootUI(), 0, 0xFFFFFFFF);
			}
			foundAnything = true;
		}
	}

	return foundAnything;
}
