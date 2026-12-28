/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "modulation/arpeggiator.h"
#include "definitions_cxx.hpp"
#include "gui/menu_item/value_scaling.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/arpeggiator_rhythms.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"
#include "util/functions.h"
#include <cstdint>

#define MIN_MPE_MODULATED_VELOCITY 10
#define ARP_DEBUG false

#if ARP_DEBUG
#define ARP_PRINTLN D_PRINTLN
#else
#define ARP_PRINTLN(...)
#endif
namespace params = deluge::modulation::params;

ArpeggiatorSettings::ArpeggiatorSettings() {

	// I'm so sorry, this is incredibly ugly, but in order to decide the default sync level, we have to look at the
	// current song, or even better the one being preloaded. Default sync level is used obviously for the default synth
	// sound if no SD card inserted, but also some synth presets, possibly just older ones, are saved without this so it
	// can be set to the default at the time of loading.
	Song* song = preLoadedSong;
	if (!song) {
		song = currentSong;
	}
	if (song) {
		syncLevel = (SyncLevel)(8 - (song->insideWorldTickMagnitude + song->insideWorldTickMagnitudeOffsetFromBPM));
	}
	else {
		syncLevel = (SyncLevel)(8 - FlashStorage::defaultMagnitude);
	}
	syncType = SYNC_TYPE_EVEN;

	lockedNoteProbabilityValues.fill(0);
	lockedBassProbabilityValues.fill(0);
	lockedSwapProbabilityValues.fill(0);
	lockedGlideProbabilityValues.fill(0);
	lockedChordProbabilityValues.fill(0);
	lockedRatchetProbabilityValues.fill(0);
	lockedReverseProbabilityValues.fill(0);
	lockedSpreadVelocityValues.fill(0);
	lockedSpreadGateValues.fill(0);
	lockedSpreadOctaveValues.fill(0);

	generateNewNotePattern();
}

ArpeggiatorForDrum::ArpeggiatorForDrum() {
	active_note.velocity = 0;
}

Arpeggiator::Arpeggiator()
    : notes(sizeof(ArpNote), 16, 0, 8, 8), notesAsPlayed(sizeof(ArpJustNoteCode), 8, 8),
      notesByPattern(sizeof(ArpJustNoteCode), 8, 8) {
	notes.emptyingShouldFreeMemory = false;
	notesAsPlayed.emptyingShouldFreeMemory = false;
	notesByPattern.emptyingShouldFreeMemory = false;
}

void ArpeggiatorForKit::removeDrumIndex(ArpeggiatorSettings* arpSettings, int32_t drumIndex) {
	constexpr auto kNote = util::to_underlying(MIDICharacteristic::NOTE);
	// Delete drumIndex from the notes, if it's held (the search finds the next row up if it isn't)
	int32_t n = notes.search(drumIndex, GREATER_OR_EQUAL);
	if (n < notes.getNumElements()
	    && ((ArpNote*)notes.getElementAddress(n))->inputCharacteristics[kNote] == drumIndex) {
		notes.deleteAtIndex(n);
		for (int32_t i = 0; i < notesAsPlayed.getNumElements(); i++) {
			if (((ArpJustNoteCode*)notesAsPlayed.getElementAddress(i))->noteCode == drumIndex) {
				notesAsPlayed.deleteAtIndex(i);
				break;
			}
		}
	}
	// The rows above move down one: so must every row index the arp holds, those it's sounding too, so their offs
	// reach them. A sounding note on the deleted row itself was stopped with it
	for (int32_t i = n; i < notes.getNumElements(); i++) {
		((ArpNote*)notes.getElementAddress(i))->inputCharacteristics[kNote]--;
	}
	for (int32_t i = 0; i < notesAsPlayed.getNumElements(); i++) {
		auto* asPlayed = (ArpJustNoteCode*)notesAsPlayed.getElementAddress(i);
		if (asPlayed->noteCode > drumIndex) {
			asPlayed->noteCode--;
		}
	}
	auto shift = [drumIndex](int16_t& row) {
		if (row == drumIndex) {
			row = ARP_NOTE_NONE;
		}
		else if (row != ARP_NOTE_NONE && row > drumIndex) {
			row--;
		}
	};
	for (int32_t i = 0; i < ARP_MAX_INSTRUCTION_NOTES; i++) {
		shift(active_note.noteCodeOnPostArp[i]);
		shift(glideNoteCodeCurrentlyOnPostArp[i]);
	}
	rearrangePatterntArpNotes(arpSettings);
}

// Both resets must clear the note statuses, not just the note lists / velocity, or a note could be handed back
// (takeNoteHeldThroughArpOff()) and started spuriously later
void Arpeggiator::reset() {
	notes.empty();
	notesAsPlayed.empty();
	notesByPattern.empty();
	anyArpeggiated = false;
	notesByPatternStale = false;
	active_note.resetPostArpArrays();
	active_note.velocity = 0;
}

// Surely this shouldn't be quite necessary?
void ArpeggiatorForDrum::reset() {
	active_note.resetPostArpArrays();
	active_note.velocity = 0;
}

void ArpeggiatorBase::resetRatchet() {
	// Ratchets
	isRatcheting = false;
	ratchetNotesMultiplier = 0;
	ratchetNotesCount = 0;
	ratchetNotesIndex = 0;
}
void ArpeggiatorBase::resetBase() {
	// Ratchets
	resetRatchet();
	// Rhythm
	notesPlayedFromRhythm = 0;
	lastNormalNotePlayedFromRhythm = 0;
	// Step repeat
	stepRepeatIndex = 0;
	// Glide
	glideOnNextNoteOff = false;
	active_note = ArpNote();
}

void ArpeggiatorForDrum::noteOn(ArpeggiatorSettings* settings, ArpParams const& arpParams, int32_t noteCode,
                                int32_t originalVelocity, ArpReturnInstruction* instruction, int32_t fromMIDIChannel,
                                int16_t const* mpeValues) {
	lastVelocity = originalVelocity;
	noteForDrum = noteCode;

	bool wasActiveBefore = active_note.velocity;

	active_note.inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] = noteCode;
	active_note.inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)] = fromMIDIChannel;
	active_note.baseVelocity = originalVelocity;
	active_note.velocity = originalVelocity; // Means note is on.
	active_note.locks = deluge::note_locks::pending.ref;

	// MIDIInstrument might set this later, but it needs to be MIDI_CHANNEL_NONE until then so it doesn't get included
	// in the survey that will happen of existing output member channels.
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		active_note.outputMemberChannel[n] = MIDI_CHANNEL_NONE;
	}
	// Update expression values
	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		active_note.mpeValues[m] = mpeValues[m];
	}

	// If we're an actual arpeggiator...
	if ((settings != nullptr) && settings->mode != ArpMode::OFF) {

		// If this was the first note-on and we want to sound a note right now...
		if (!wasActiveBefore) {
			playedFirstArpeggiatedNoteYet = false;
			gateCurrentlyActive = false;

			if (!isClockActive() || settings->syncLevel == SYNC_LEVEL_NONE) {
				switchNoteOn(settings, arpParams, instruction, false);
			}
		}

		// Don't do the note-on now, it'll happen automatically at next render
	}

	// Or otherwise, just switch the note on.
	else {
		// Apply randomizer
		calculateRandomizerAmounts(settings, arpParams);
		notesPlayedFromLockedRandomizer = (notesPlayedFromLockedRandomizer + 1) % RANDOMIZER_LOCK_MAX_SAVED_VALUES;

		if (isPlayNoteForCurrentStep) {
			// Play a note

			active_note.baseVelocity = originalVelocity;
			// Now apply velocity spread to the base velocity
			uint8_t velocity = calculateSpreadVelocity(originalVelocity, spreadVelocityForCurrentStep);
			active_note.velocity = velocity; // calculated modified velocity

			// Set the note to be played
			active_note.noteCodeOnPostArp[0] = noteCode;
			active_note.noteStatus[0] = ArpNoteStatus::PLAYING;
			for (int32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				// Clean rest of slots
				active_note.noteCodeOnPostArp[n] = ARP_NOTE_NONE;
				active_note.outputMemberChannel[n] = MIDI_CHANNEL_NONE;
				active_note.noteStatus[n] = ArpNoteStatus::OFF;
			}
			instruction->invertReversed =
			    invertReversedFromKitArp ? !isPlayReverseForCurrentStep : isPlayReverseForCurrentStep;
			instruction->arpNoteOn = &active_note;
			active_note.sampleSyncLength = instruction->sampleSyncLengthOn;
		}
	}
}

void ArpeggiatorForDrum::noteOff(ArpeggiatorSettings* settings, int32_t noteCodePreArp,
                                 ArpReturnInstruction* instruction) {

	// If no arpeggiation...
	if ((settings == nullptr) || settings->mode == ArpMode::OFF) {
		instruction->noteCodeOffPostArp[0] = noteCodePreArp;
		instruction->outputMIDIChannelOff[0] = active_note.outputMemberChannel[0];
		active_note.noteCodeOnPostArp[0] = ARP_NOTE_NONE;
		active_note.outputMemberChannel[0] = MIDI_CHANNEL_NONE;
		active_note.noteStatus[0] = ArpNoteStatus::OFF;
		for (int32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			// If no arp, rest of chord notes are for sure disabled
			instruction->noteCodeOffPostArp[n] = ARP_NOTE_NONE;
			instruction->outputMIDIChannelOff[n] = MIDI_CHANNEL_NONE;
		}
	}

	// Or if yes arpeggiation...
	else {
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			// Set all glide chord notes
			instruction->glideNoteCodeOffPostArp[n] = glideNoteCodeCurrentlyOnPostArp[n];
			instruction->glideOutputMIDIChannelOff[n] = outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n];
			// Clean the temp state
			glideNoteCodeCurrentlyOnPostArp[n] = ARP_NOTE_NONE;
			outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n] = MIDI_CHANNEL_NONE;

			// Set all chord notes
			instruction->noteCodeOffPostArp[n] = active_note.noteCodeOnPostArp[n];
			instruction->outputMIDIChannelOff[n] = active_note.outputMemberChannel[n];
		}
	}
	active_note.resetPostArpArrays();

	active_note.velocity = 0; // Means note is off
}

// May return the instruction for a note-on, or no instruction. The noteCode instructed might be some octaves up from
// that provided here.
void Arpeggiator::noteOn(ArpeggiatorSettings* settings, ArpParams const& arpParams, int32_t noteCode,
                         int32_t originalVelocity, ArpReturnInstruction* instruction, int32_t fromMIDIChannel,
                         int16_t const* mpeValues) {
	lastVelocity = originalVelocity;

	bool note_exists = false;

	ArpNote* arp_note = nullptr;

	int32_t notes_key = notes.search(noteCode, GREATER_OR_EQUAL);
	if (notes_key < notes.getNumElements()) [[unlikely]] {
		arp_note = (ArpNote*)notes.getElementAddress(notes_key);
		if (arp_note->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] == noteCode) {
			note_exists = true;
		}
	}

	if (note_exists) {
		// If note exists already, do nothing if we are an arpeggiator, and if not, go to noteinserted to update
		// midiChannel
		if ((settings != nullptr) && settings->mode != ArpMode::OFF) {
			// Except take the latest note-on's parameter locks, as the arp-off path below does
			arp_note->locks = deluge::note_locks::pending.ref;
			return; // If we're an arpeggiator, return
		}
	}
	// If note does not exist yet in the arrays, we must insert it in both
	else {

		// ORDERED NOTES

		// Insert it in notes array
		Error error = notes.insertAtIndex(notes_key);
		if (error != Error::NONE) {
			return;
		}
		// Save arpNote
		arp_note = static_cast<ArpNote*>(notes.getElementAddress(notes_key));
		arp_note->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] = noteCode;
		arp_note->baseVelocity = originalVelocity;
		arp_note->velocity = originalVelocity;

		// MIDIInstrument might set this, but it needs to be MIDI_CHANNEL_NONE until then so it
		// doesn't get included in the survey that will happen of existing output member
		// channels.
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			arp_note->outputMemberChannel[n] = MIDI_CHANNEL_NONE;
		}
		// Update expression values
		for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
			arp_note->mpeValues[m] = mpeValues[m];
		}

		// "PLAYED ORDER" NOTES

		// Insert it in notesAsPlayed array
		int32_t notes_as_played_index = notesAsPlayed.getNumElements();
		error = notesAsPlayed.insertAtIndex(notes_as_played_index); // always insert at the end or the array
		if (error != Error::NONE) {
			return;
		}
		// Save arpNote
		auto* arp_as_played_note =
		    static_cast<ArpJustNoteCode*>(notesAsPlayed.getElementAddress(notes_as_played_index));
		arp_as_played_note->noteCode = noteCode;

		// "PATTERN" NOTES

		rearrangePatterntArpNotes(settings);
	}

	// This is here so that "stealing" a note being edited can then replace its MPE data during
	// editing. Kind of a hacky solution, but it works for now.
	arp_note->inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)] = fromMIDIChannel;
	arp_note->sampleSyncLength = instruction->sampleSyncLengthOn;
	arp_note->locks = deluge::note_locks::pending.ref;

	// If we're an arpeggiator...
	if (!arpIsOff(settings)) {

		// If this was the first note-on and we want to sound a note right now...
		if (notes.getNumElements() == 1) {
			playedFirstArpeggiatedNoteYet = false;
			gateCurrentlyActive = false;

			if (!isClockActive() || settings->syncLevel == SYNC_LEVEL_NONE) {
				switchNoteOn(settings, arpParams, instruction, false);
			}
		}

		// Or if the arpeggiator was already sounding
		else {
			if (whichNoteCurrentlyOnPostArp >= notes_key) {
				whichNoteCurrentlyOnPostArp++;
			}
		}
		// Don't do the note-on now, it'll happen automatically at next render
	}
	else {
		// Apply randomizer
		calculateRandomizerAmounts(settings, arpParams);
		notesPlayedFromLockedRandomizer = (notesPlayedFromLockedRandomizer + 1) % RANDOMIZER_LOCK_MAX_SAVED_VALUES;

		if (isPlayNoteForCurrentStep) {
			// Play a note

			arp_note->baseVelocity = originalVelocity;
			// Now apply velocity spread to the base velocity
			uint8_t velocity = calculateSpreadVelocity(originalVelocity, spreadVelocityForCurrentStep);
			arp_note->velocity = velocity; // calculated modified velocity

			// If this note is already sounding (e.g. auditioned while the sequencer plays it), switch it off before
			// sounding it again. Both note-ons share this one ArpNote, so only one note-off will ever come out for
			// them, and a receiver that counts note-ons (like a mono synth's note stack) would hold the note forever.
			// Callers that manage their own voices (Sound) ignore this note-off
			if (note_exists && arp_note->noteStatus[0] == ArpNoteStatus::PLAYING
			    && arp_note->noteCodeOnPostArp[0] != ARP_NOTE_NONE) {
				instruction->noteCodeOffPostArp[0] = arp_note->noteCodeOnPostArp[0];
				instruction->outputMIDIChannelOff[0] = arp_note->outputMemberChannel[0];
				// So MPE output doesn't count the old note when choosing a member channel for the new one
				arp_note->outputMemberChannel[0] = MIDI_CHANNEL_NONE;
			}

			// Set the note to be played
			arp_note->noteCodeOnPostArp[0] = noteCode;
			arp_note->noteStatus[0] = ArpNoteStatus::PLAYING;
			for (int32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				// Clean rest of chord note slots
				arp_note->noteCodeOnPostArp[n] = ARP_NOTE_NONE;
				arp_note->noteStatus[n] = ArpNoteStatus::OFF;
			}
			instruction->invertReversed = isPlayReverseForCurrentStep;
			instruction->arpNoteOn = arp_note;
		}
	}
}

void Arpeggiator::noteOff(ArpeggiatorSettings* settings, int32_t noteCodePreArp, ArpReturnInstruction* instruction) {
	int32_t notesKey = notes.search(noteCodePreArp, GREATER_OR_EQUAL);
	if (notesKey < notes.getNumElements()) {

		ArpNote* arpNote = (ArpNote*)notes.getElementAddress(notesKey);
		if (arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] == noteCodePreArp) {
			bool arpOff = (settings == nullptr) || settings->mode == ArpMode::OFF;
			// If no arpeggiation...
			if (arpOff) {
				instruction->noteCodeOffPostArp[0] = noteCodePreArp;
				instruction->outputMIDIChannelOff[0] = arpNote->outputMemberChannel[0];
				arpNote->outputMemberChannel[0] = MIDI_CHANNEL_NONE;
				arpNote->noteStatus[0] = ArpNoteStatus::OFF;
				for (int32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					// If no arp, rest of chord notes are for sure disabled
					instruction->noteCodeOffPostArp[n] = ARP_NOTE_NONE;
					instruction->outputMIDIChannelOff[n] = MIDI_CHANNEL_NONE;
					arpNote->outputMemberChannel[n] = MIDI_CHANNEL_NONE;
					arpNote->noteStatus[n] = ArpNoteStatus::OFF;
				}
			}

			// Or if yes arpeggiation
			else {
				// Switch off what the arp is sounding if it's this note's, or if this is the last note held, so
				// nothing it sounds is left without an off once the notes are gone. whichNoteCurrentlyOnPostArp
				// doesn't accurately tell which note is sounding with bass/swapped/asplayed/pattern modes
				bool sounding =
				    active_note.inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] == noteCodePreArp;
				if (sounding || notes.getNumElements() == 1) {
					switchOffSoundingNotes(instruction);
				}
				arpNote->resetPostArpArrays();
			}
			notes.deleteAtIndex(notesKey);

			// We must also search and delete from notesAsPlayed
			int numNotes = notesAsPlayed.getNumElements();
			for (int32_t i = 0; i < numNotes; i++) {
				ArpJustNoteCode* arpAsPlayedNote = (ArpJustNoteCode*)notesAsPlayed.getElementAddress(i);
				if (arpAsPlayedNote->noteCode == noteCodePreArp) {
					notesAsPlayed.deleteAtIndex(i);
					if (arpOff && i == numNotes - 1 && i > 0) {
						// if we're not arpeggiating then pass the second last note back - cv instruments will snap back
						// to it (like playing a normal mono synth)
						ArpJustNoteCode* lastArpAsPlayedNote = (ArpJustNoteCode*)notesAsPlayed.getElementAddress(i - 1);
						int32_t newNotesKey = notes.search(lastArpAsPlayedNote->noteCode, GREATER_OR_EQUAL);
						if (newNotesKey < notes.getNumElements()) [[likely]] {
							ArpNote* lastArpNote = (ArpNote*)notes.getElementAddress(newNotesKey);
							lastArpNote->noteCodeOnPostArp[0] =
							    lastArpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)];
							for (int32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
								// Clean rest of chord note slots
								lastArpNote->noteCodeOnPostArp[n] = ARP_NOTE_NONE;
								lastArpNote->noteStatus[n] = ArpNoteStatus::OFF;
							}
							instruction->arpNoteOn = lastArpNote;
						}
					}
					break;
				}
			}

			// We must also rearrange notesByPattern as the note order may have changed completely
			rearrangePatterntArpNotes(settings);

			if (whichNoteCurrentlyOnPostArp >= notesKey) {
				whichNoteCurrentlyOnPostArp--; // Beware - this could send it negative
				if (whichNoteCurrentlyOnPostArp < 0) {
					whichNoteCurrentlyOnPostArp = 0;
				}
			}

			if (isRatcheting && (ratchetNotesIndex >= ratchetNotesCount || !isClockActive())) {
				// If it was ratcheting but it reached the last note in the ratchet or play was stopped
				// then we can reset the ratchet temp values in advance
				resetRatchet();
			}
		}
	}

	if (notes.getNumElements() == 0) {
		// Playback was stopped, or, at least, all notes have been released
		// so we can reset the ratchet temp values and the rhythm temp values
		resetBase();
		playedFirstArpeggiatedNoteYet = false;
	}
}
bool Arpeggiator::takeNoteHeldThroughArpOff(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction) {
	if (!arpIsOff(settings) || !anyArpeggiated) {
		return false;
	}
	for (int i = 0; i < notes.getNumElements(); i++) {
		auto* arp_note = static_cast<ArpNote*>(notes.getElementAddress(i));
		if (arp_note->noteStatus[0] != ArpNoteStatus::ARPEGGIATED) {
			continue;
		}
		if (arp_note->noteCodeOnPostArp[0] == ARP_NOTE_NONE) {
			arp_note->noteStatus[0] = ArpNoteStatus::OFF; // Nothing to play
			continue;
		}
		for (auto& status : arp_note->noteStatus) {
			if (status == ArpNoteStatus::ARPEGGIATED) {
				status = ArpNoteStatus::PLAYING;
			}
		}
		instruction->arpNoteOn = arp_note;
		instruction->sampleSyncLengthOn = arp_note->sampleSyncLength;
		return true;
	}
	anyArpeggiated = false;
	return false;
}

void ArpeggiatorBase::switchOffSoundingNotes(ArpReturnInstruction* instruction) {
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		instruction->glideNoteCodeOffPostArp[n] = glideNoteCodeCurrentlyOnPostArp[n];
		instruction->glideOutputMIDIChannelOff[n] = outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n];
		glideNoteCodeCurrentlyOnPostArp[n] = ARP_NOTE_NONE;
		outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n] = MIDI_CHANNEL_NONE;
	}
	if (gateCurrentlyActive) {
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			instruction->noteCodeOffPostArp[n] = active_note.noteCodeOnPostArp[n];
			instruction->outputMIDIChannelOff[n] = active_note.outputMemberChannel[n];
		}
		active_note.resetPostArpArrays();
		gateCurrentlyActive = false;
	}
	glideOnNextNoteOff = false;
}

bool ArpeggiatorBase::isClockActive() const {
	return simulate_clock_ || playbackHandler.isEitherClockActive();
}

void ArpeggiatorBase::switchAnyNoteOff(ArpReturnInstruction* instruction) {
	if (gateCurrentlyActive) {
		// Schedule any glided note to be turned off
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			// Set all glide chord notes (if there were any saved from a previous switchAnyNoteOff call)
			instruction->glideNoteCodeOffPostArp[n] = glideNoteCodeCurrentlyOnPostArp[n];
			instruction->glideOutputMIDIChannelOff[n] = outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n];
			// Clean the temp state
			glideNoteCodeCurrentlyOnPostArp[n] = ARP_NOTE_NONE;
			outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n] = MIDI_CHANNEL_NONE;
		}
		if (glideOnNextNoteOff) {
			// The notes currently on post arp need to be saved to the glidenote temp array for the next note off to
			// also send them
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				// Move note codes from normal to glide
				glideNoteCodeCurrentlyOnPostArp[n] = active_note.noteCodeOnPostArp[n];
				outputMIDIChannelForGlideNoteCurrentlyOnPostArp[n] = active_note.outputMemberChannel[n];
				// Clean the temp state
				active_note.noteStatus[n] = ArpNoteStatus::OFF;
				active_note.noteCodeOnPostArp[n] = ARP_NOTE_NONE;
				active_note.outputMemberChannel[n] = MIDI_CHANNEL_NONE;
			}
			glideOnNextNoteOff = false;
		}
		else {
			// Schedule normal note to be turned off (if no glide set to happen now)
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				// Set all chord notes
				instruction->noteCodeOffPostArp[n] = active_note.noteCodeOnPostArp[n];
				instruction->outputMIDIChannelOff[n] = active_note.outputMemberChannel[n];
				// Clean the temp state
				active_note.noteStatus[n] = ArpNoteStatus::OFF;
			}
		}
		gateCurrentlyActive = false;
	}
}

// Sets up the ratchet state if the probability is met
void ArpeggiatorBase::maybeSetupNewRatchet(ArpeggiatorSettings* settings, ArpParams const& arpParams) {
	isRatcheting = isPlayRatchetForCurrentStep
	               && arpParams.ratchetAmount() > 0
	               // For the highest sync we can't divide the time any more, so not possible to ratchet
	               && !(settings->syncType == SYNC_TYPE_EVEN && settings->syncLevel == SyncLevel::SYNC_LEVEL_256TH);
	if (isRatcheting) {
		ratchetNotesMultiplier = getRandomWeighted2BitsAmount(arpParams.ratchetAmount());
		ratchetNotesCount = 1 << ratchetNotesMultiplier;
		if (settings->syncLevel == SyncLevel::SYNC_LEVEL_128TH) {
			// If the sync level is 128th, we can't have a ratchet of more than 2 notes, so we set it to the minimum
			ratchetNotesMultiplier = 1;
			ratchetNotesCount = 2;
		}
		else if (settings->syncLevel == SyncLevel::SYNC_LEVEL_64TH) {
			// If the sync level is 64th, the maximum ratchet can be of 4 notes (8 not allowed)
			ratchetNotesMultiplier = std::max(2_u32, ratchetNotesMultiplier);
			ratchetNotesCount = std::max(4_u32, ratchetNotesCount);
		}
		if (ratchetNotesMultiplier == 0) {
			// Ratchet probability evaluated to "no ratchet", so we update the status as if ratchet didn't happen
			isRatcheting = false;
			ratchetNotesCount = 0;
		}
	}
	else {
		ratchetNotesMultiplier = 0;
		ratchetNotesCount = 0;
	}
	ratchetNotesIndex = 0;
}

uint32_t ArpeggiatorBase::calculateSpreadVelocity(uint8_t velocity, int32_t spreadVelocityForCurrentStep) {
	if (spreadVelocityForCurrentStep == 0) {
		// No spreading
		return velocity;
	}
	int32_t signedVelocity = (int32_t)velocity;
	int32_t diff = 0;
	if (spreadVelocityForCurrentStep < 0) {
		// Reducing velocity
		diff = -(multiply_32x32_rshift32((-spreadVelocityForCurrentStep) << 24, signedVelocity - 1) << 1);
	}
	else {
		// Increasing velocity
		diff = (multiply_32x32_rshift32(spreadVelocityForCurrentStep << 24, 127 - signedVelocity) << 1);
	}
	signedVelocity = signedVelocity + diff;
	// And fix it if out of bounds
	if (signedVelocity < 1) {
		signedVelocity = 1;
	}
	else if (signedVelocity > 127) {
		signedVelocity = 127;
	}
	// Convert back to unsigned
	return (uint32_t)signedVelocity;
}

// Returns if the arpeggiator should advance to next note or not
bool ArpeggiatorBase::evaluateRhythm(uint32_t rhythm, bool isRatchet) {
	// If it is a rachet, use the last normal note played index, but it it is not a ratchet, play the new rhythm index
	int32_t rhythmPatternIndex = isRatchet ? lastNormalNotePlayedFromRhythm : notesPlayedFromRhythm;
	int32_t numberOfRhythmSteps = arpRhythmPatterns[rhythm].length;
	rhythmPatternIndex = rhythmPatternIndex % numberOfRhythmSteps; // normalize the index just in case
	return arpRhythmPatterns[rhythm].steps[rhythmPatternIndex];
}

// Returns if the arpeggiator should play the next note or not
bool ArpeggiatorBase::evaluateNoteProbability(bool isRatchet) {
	// If it is a rachet, use the last value, but it it is not a ratchet, use the calculated value
	return isRatchet ? lastNormalNotePlayedFromNoteProbability : isPlayNoteForCurrentStep;
}

// Returns if the arpeggiator should play the bass note instead of the normal note
bool ArpeggiatorBase::evaluateBassProbability(bool isRatchet) {
	// If it is a rachet, use the last value, but it it is not a ratchet, use the calculated value
	return isRatchet ? lastNormalNotePlayedFromBassProbability : isPlayBassForCurrentStep;
}

bool ArpeggiatorBase::evaluateSwapProbability(bool isRatchet) {
	// If it is a rachet, use the last value, but it it is not a ratchet, use the calculated value
	return isRatchet ? lastNormalNotePlayedFromSwapProbability : isPlayRandomStepForCurrentStep;
}

// Returns if the arpeggiator should play the bass note instead of the normal note
bool ArpeggiatorBase::evaluateReverseProbability(bool isRatchet) {
	// If it is a rachet, use the last value, but it it is not a ratchet, use the calculated value
	return isRatchet ? lastNormalNotePlayedFromReverseProbability : isPlayReverseForCurrentStep;
}

// Returns if the arpeggiator should play a chord instead of the normal note
bool ArpeggiatorBase::evaluateChordProbability(bool isRatchet) {
	// If it is a rachet, use the last value, but it it is not a ratchet, use the calculated value
	return isRatchet ? lastNormalNotePlayedFromChordProbability : isPlayChordForCurrentStep;
}

// Returns if note should be played
void ArpeggiatorBase::executeArpStep(ArpeggiatorSettings* settings, ArpParams const& arpParams, uint8_t numActiveNotes,
                                     bool isRatchet, uint32_t maxSequenceLength, uint32_t rhythm,
                                     bool* shouldCarryOnRhythmNote, bool* shouldPlayNote, bool* shouldPlayBassNote,
                                     bool* shouldPlayRandomStep, bool* shouldPlayReverseNote,
                                     bool* shouldPlayChordNote) {

	// Here we reset the arpeggiator sequence based on several possible conditions
	if (settings->flagForceArpRestart) {
		// If flagged to restart sequence, do it now and reset the flag
		playedFirstArpeggiatedNoteYet = false;
		settings->flagForceArpRestart = false;
	}
	if (!isRatchet
	    && (!playedFirstArpeggiatedNoteYet
	        || (maxSequenceLength > 0 && notesPlayedFromSequence >= maxSequenceLength))) {
		// Reset first note flag
		playedFirstArpeggiatedNoteYet = false;
		// Reset indexes
		notesPlayedFromSequence = 0;
		notesPlayedFromRhythm = 0;
		lastNormalNotePlayedFromRhythm = 0;
		notesPlayedFromLockedRandomizer = 0;
		randomNotesPlayedFromOctave = 0;
		stepRepeatIndex = 0;
		whichNoteCurrentlyOnPostArp = 0;
		glideOnNextNoteOff = false;
	}

	// Probabilities
	*shouldCarryOnRhythmNote = evaluateRhythm(rhythm, isRatchet);
	if (*shouldCarryOnRhythmNote && !isRatchet) {
		// Calculate randomizer amounts only for non-silent and non-ratchet notes
		calculateRandomizerAmounts(settings, arpParams);
	}
	*shouldPlayNote = evaluateNoteProbability(isRatchet);
	*shouldPlayBassNote = evaluateBassProbability(isRatchet);
	*shouldPlayRandomStep = evaluateSwapProbability(isRatchet);
	*shouldPlayReverseNote = evaluateReverseProbability(isRatchet);
	*shouldPlayChordNote = evaluateChordProbability(isRatchet);

	if (isRatchet) {
		// Increment ratchet note index if we are ratcheting
		ratchetNotesIndex++;
	}
	else {
		// If this is a normal note event (not ratchet) we take here the opportunity to setup a
		// ratchet burst and also make all the necessary calculations for the next note to be played

		if (*shouldCarryOnRhythmNote) {
			// Setup ratchet
			maybeSetupNewRatchet(settings, arpParams);

			// If which-note not actually set up yet...
			if (!playedFirstArpeggiatedNoteYet) {
				// Set the initial note and octave values and directions
				setInitialNoteAndOctave(settings, numActiveNotes);
			}
			else {
				// Move indexes to the next note in the sequence, according to OctaveMode, NoteMode and StepRepeat
				calculateNextNoteAndOrOctave(settings, numActiveNotes);
			}

			// Increase pattern related indexes
			increasePatternIndexes(settings->numStepRepeats);

			// As we have set a note and an octave, we can say we have played a note
			playedFirstArpeggiatedNoteYet = true;

			// Save last note played from rhythm
			lastNormalNotePlayedFromRhythm = notesPlayedFromRhythm;

			// Save last note played from probability
			lastNormalNotePlayedFromNoteProbability = *shouldPlayNote;

			// Save last note played from probability
			lastNormalNotePlayedFromBassProbability = *shouldPlayBassNote;

			// Save last note played from probability
			lastNormalNotePlayedFromSwapProbability = *shouldPlayRandomStep;

			// Save last note played from probability
			lastNormalNotePlayedFromReverseProbability = *shouldPlayReverseNote;

			// Save last note played from probability
			lastNormalNotePlayedFromChordProbability = *shouldPlayChordNote;
		}

		// Increase steps played from the sequence or rhythm for both silent and non-silent notes
		increaseSequenceIndexes(maxSequenceLength, rhythm);
	}
}

// Increase random, sequence, rhythm and spread indexes
void ArpeggiatorBase::increasePatternIndexes(uint8_t numStepRepeats) {
	// Randome Notes from octave
	randomNotesPlayedFromOctave++;

	// Randomizer
	notesPlayedFromLockedRandomizer = (notesPlayedFromLockedRandomizer + 1) % RANDOMIZER_LOCK_MAX_SAVED_VALUES;

	// Step repeat
	stepRepeatIndex++;
	if (stepRepeatIndex >= numStepRepeats) {
		stepRepeatIndex = 0;
	}
}

// Increase random, sequence, rhythm and spread indexes
void ArpeggiatorBase::increaseSequenceIndexes(uint32_t maxSequenceLength, uint32_t rhythm) {
	// Sequence Length
	if (maxSequenceLength > 0) {
		notesPlayedFromSequence++;
	}
	// Rhythm
	notesPlayedFromRhythm = (notesPlayedFromRhythm + 1) % arpRhythmPatterns[rhythm].length;
}

void ArpeggiatorForDrum::switchNoteOn(ArpeggiatorSettings* settings, ArpParams const& arpParams,
                                      ArpReturnInstruction* instruction, bool isRatchet) {
	// Get params
	uint32_t maxSequenceLength = computeCurrentValueForUnsignedMenuItem(arpParams.sequenceLength());
	uint32_t rhythm = computeCurrentValueForUnsignedMenuItem(arpParams.rhythm());

	// Probabilities
	bool shouldCarryOnRhythmNote;
	bool shouldPlayNote;
	bool shouldPlayBassNote;
	bool shouldPlayRandomStep;
	bool shouldPlayReverseNote;
	bool shouldPlayChordNote;

	// Execute all the step calculations
	uint8_t numActiveNotes = chordTypeNoteCount[settings->chordTypeIndex];
	executeArpStep(settings, arpParams, numActiveNotes, isRatchet, maxSequenceLength, rhythm, &shouldCarryOnRhythmNote,
	               &shouldPlayNote, &shouldPlayBassNote, &shouldPlayRandomStep, &shouldPlayReverseNote,
	               &shouldPlayChordNote);

	// Clamp the index to the real range, as the synth arpeggiator does: stepping can leave it at -1 (e.g. octave mode
	// ALTERNATE at the top octave with a single note) and it indexes the chord offsets table below
	whichNoteCurrentlyOnPostArp = std::clamp<int16_t>(whichNoteCurrentlyOnPostArp, 0, std::max(numActiveNotes - 1, 0));

	if (shouldCarryOnRhythmNote && shouldPlayNote) {
		// Set Gate as active
		gateCurrentlyActive = true;
		if (!isRatchet) {
			// Reset gate position (only for normal notes)
			gatePos = 0;
		}

		uint8_t velocity = active_note.baseVelocity;

		if (settings->mpeVelocity != ArpMpeModSource::OFF) {
			// Check if we need to update velocity with some MPE value
			switch (settings->mpeVelocity) {
			case ArpMpeModSource::AFTERTOUCH:
				velocity = active_note.mpeValues[util::to_underlying(Expression::Z_PRESSURE)] >> 8;
				break;
			case ArpMpeModSource::MPE_Y:
				velocity = active_note.mpeValues[util::to_underlying(Expression::Y_SLIDE_TIMBRE)] >> 8;
				// velocity = ((arpNote.mpeValues[util::to_underlying(Expression::Y_SLIDE_TIMBRE)] >> 1) + (1 << 14)) >>
				// 8;
				break;
			// explicit fallthrough case
			case ArpMpeModSource::OFF:;
			}
			// Fix base velocity if it's outside of MPE-controlled bounds
			if (velocity < MIN_MPE_MODULATED_VELOCITY) {
				velocity = MIN_MPE_MODULATED_VELOCITY;
			}
		}
		active_note.baseVelocity = velocity;
		// Now apply velocity spread to the base velocity
		velocity = calculateSpreadVelocity(velocity, spreadVelocityForCurrentStep);
		active_note.velocity = velocity;
		// Get current sequence note
		int16_t note;
		if (shouldPlayBassNote) {
			// Bass note
			note = noteForDrum;
		}
		else if (shouldPlayRandomStep) {
			// Random step. Its chord note is drawn before its octave, in statements of their own: drawn within one
			// expression, which comes first would be the compiler's choice
			const uint8_t chordNoteDraw = getRandom255();
			const uint8_t octaveDraw = getRandom255();
			const int16_t chordNote =
			    chordTypeSemitoneOffsets[settings->chordTypeIndex][(chordNoteDraw % numActiveNotes) % MAX_CHORD_NOTES];
			note = noteForDrum + chordNote + (int16_t)(octaveDraw % settings->numOctaves) * 12;
		}
		else {
			// Normal pattern step
			int16_t diff = (int16_t)currentOctave * 12;
			if (spreadOctaveForCurrentStep != 0) {
				// Now apply octave spread to the base note
				diff = diff + spreadOctaveForCurrentStep * 12;
			}
			note = noteForDrum
			       + chordTypeSemitoneOffsets[settings->chordTypeIndex][whichNoteCurrentlyOnPostArp % MAX_CHORD_NOTES]
			       + diff;
		}
		// And fix it if out of bounds
		if (note < 0) {
			note = 0;
		}
		else if (note > 127) {
			note = 127;
		}
		// Set the note to be played
		// (Only one note, chord polyphony/probability is not available in kit rows)
		active_note.noteCodeOnPostArp[0] = note;
		active_note.noteStatus[0] = ArpNoteStatus::PLAYING;
		for (int32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			// Clean rest of chord note slots
			active_note.noteStatus[n] = ArpNoteStatus::OFF;
			active_note.noteCodeOnPostArp[n] = ARP_NOTE_NONE;
		}
		instruction->invertReversed = invertReversedFromKitArp ? !shouldPlayReverseNote : shouldPlayReverseNote;
		instruction->arpNoteOn = &active_note;
		active_note.sampleSyncLength = instruction->sampleSyncLengthOn;

		// If this is going to be a glide note, we need to flag it (not compatible with ratchets)
		if (isPlayGlideForCurrentStep && !isRatcheting) {
			glideOnNextNoteOff = true;
		}
	}
}

bool ArpeggiatorBase::getRandomProbabilityResult(uint32_t value) {
	if (value == 0) {
		return false; // If value at min probability, return always false
	}
	if (value == std::numeric_limits<uint32_t>::max()) {
		return true; // If value at max probability, return always true
	}
	uint32_t randomChance = random(65535);
	return (value >> 16) >= randomChance;
}

int8_t ArpeggiatorBase::getRandomBipolarProbabilityAmount(uint32_t value) {
	if (value == 0) {
		return 0;
	}
	int32_t randValue = multiply_32x32_rshift32(q31_mult(sampleTriangleDistribution(), value >> 1), 255);
	if (randValue < -127) {
		return -127;
	}
	else if (randValue > 127) {
		return 127;
	}
	return randValue;
}
int8_t ArpeggiatorBase::getRandomWeighted2BitsAmount(uint32_t value) {
	if (value == 0) {
		return 0;
	}
	return std::abs(multiply_32x32_rshift32(q31_mult(sampleTriangleDistribution(), value >> 1), 5));
}

void ArpeggiatorBase::calculateRandomizerAmounts(ArpeggiatorSettings* settings, ArpParams const& arpParams) {
	if (settings->randomizerLock) {
		// Store generated randomized values in an array so we can repeat the sequence
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedNoteProbabilityParameterValue != arpParams.noteProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedNoteProbabilityValues[i] = getRandomProbabilityResult(arpParams.noteProbability());
			}
			settings->lastLockedNoteProbabilityParameterValue = arpParams.noteProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedBassProbabilityParameterValue != arpParams.bassProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedBassProbabilityValues[i] = getRandomProbabilityResult(arpParams.bassProbability());
			}
			settings->lastLockedBassProbabilityParameterValue = arpParams.bassProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedSwapProbabilityParameterValue != arpParams.swapProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedSwapProbabilityValues[i] = getRandomProbabilityResult(arpParams.swapProbability());
			}
			settings->lastLockedSwapProbabilityParameterValue = arpParams.swapProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedGlideProbabilityParameterValue != arpParams.glideProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedGlideProbabilityValues[i] = getRandomProbabilityResult(arpParams.glideProbability());
			}
			settings->lastLockedGlideProbabilityParameterValue = arpParams.glideProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedReverseProbabilityParameterValue != arpParams.reverseProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedReverseProbabilityValues[i] =
				    getRandomProbabilityResult(arpParams.reverseProbability());
			}
			settings->lastLockedReverseProbabilityParameterValue = arpParams.reverseProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedChordProbabilityParameterValue != arpParams.chordProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedChordProbabilityValues[i] = getRandomProbabilityResult(arpParams.chordProbability());
			}
			settings->lastLockedChordProbabilityParameterValue = arpParams.chordProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedRatchetProbabilityParameterValue != arpParams.ratchetProbability()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedRatchetProbabilityValues[i] =
				    getRandomProbabilityResult(arpParams.ratchetProbability());
			}
			settings->lastLockedRatchetProbabilityParameterValue = arpParams.ratchetProbability();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedSpreadVelocityParameterValue != arpParams.spreadVelocity()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedSpreadVelocityValues[i] =
				    getRandomBipolarProbabilityAmount(arpParams.spreadVelocity()); // negative
			}
			settings->lastLockedSpreadVelocityParameterValue = arpParams.spreadVelocity();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedSpreadGateParameterValue != arpParams.spreadGate()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedSpreadGateValues[i] = getRandomBipolarProbabilityAmount(arpParams.spreadGate());
			}
			settings->lastLockedSpreadGateParameterValue = arpParams.spreadGate();
		}
		if (resetLockedRandomizerValuesNextTime
		    || settings->lastLockedSpreadOctaveParameterValue != arpParams.spreadOctave()) {
			for (int i = 0; i < RANDOMIZER_LOCK_MAX_SAVED_VALUES; i++) {
				settings->lockedSpreadOctaveValues[i] = getRandomWeighted2BitsAmount(arpParams.spreadOctave());
			}
			settings->lastLockedSpreadOctaveParameterValue = arpParams.spreadOctave();
		}
		resetLockedRandomizerValuesNextTime = false;

		isPlayNoteForCurrentStep =
		    settings->lockedNoteProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		isPlayBassForCurrentStep =
		    settings->lockedBassProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		isPlayRandomStepForCurrentStep =
		    settings->lockedSwapProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		isPlayGlideForCurrentStep =
		    settings->lockedGlideProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		isPlayReverseForCurrentStep =
		    settings->lockedReverseProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		isPlayChordForCurrentStep =
		    settings->lockedChordProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		isPlayRatchetForCurrentStep =
		    settings->lockedRatchetProbabilityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES]
		    != 0;
		spreadVelocityForCurrentStep =
		    settings->lockedSpreadVelocityValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES];
		spreadGateForCurrentStep =
		    settings->lockedSpreadGateValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES];
		spreadOctaveForCurrentStep =
		    settings->lockedSpreadOctaveValues[notesPlayedFromLockedRandomizer % RANDOMIZER_LOCK_MAX_SAVED_VALUES];
	}
	else {
		// Lively create new randomized values on the fly each time a note is played
		isPlayNoteForCurrentStep = getRandomProbabilityResult(arpParams.noteProbability());
		isPlayBassForCurrentStep = getRandomProbabilityResult(arpParams.bassProbability());
		isPlayRandomStepForCurrentStep = getRandomProbabilityResult(arpParams.swapProbability());
		isPlayGlideForCurrentStep = getRandomProbabilityResult(arpParams.glideProbability());
		isPlayReverseForCurrentStep = getRandomProbabilityResult(arpParams.reverseProbability());
		isPlayChordForCurrentStep = getRandomProbabilityResult(arpParams.chordProbability());
		isPlayRatchetForCurrentStep = getRandomProbabilityResult(arpParams.ratchetProbability());
		spreadVelocityForCurrentStep = getRandomBipolarProbabilityAmount(arpParams.spreadVelocity());
		spreadGateForCurrentStep = getRandomBipolarProbabilityAmount(arpParams.spreadGate());
		spreadOctaveForCurrentStep = getRandomWeighted2BitsAmount(arpParams.spreadOctave());
		// Rest locked values
		resetLockedRandomizerValuesNextTime = true;
	}
}

void ArpeggiatorBase::calculateNextNoteAndOrOctave(ArpeggiatorSettings* settings, uint8_t numActiveNotes) {
	if (stepRepeatIndex > 0) {
		// Don't got to next step if we still have to repeat the previous one
		//  stepRepeatIndex = 0 means we move to the next step
		//  stepRepeatIndex > 0 means we are in a "repeated" step
		return;
	}
	// If FULL-RANDOM (RANDOM for both Note and Octave)
	// we do the same thing whether playedFirstArpeggiatedNoteYet or not
	if (settings->noteMode == ArpNoteMode::RANDOM && settings->octaveMode == ArpOctaveMode::RANDOM) {
		whichNoteCurrentlyOnPostArp = getRandom255() % numActiveNotes;
		currentOctave = getRandom255() % settings->numOctaves;
		// Must set all these variables here, even though RANDOM
		// doesn't use them, in case user changes arp mode.
		currentOctaveDirection = 1;
		randomNotesPlayedFromOctave = 0;
		currentDirection = 1;
	}

	// Or not FULL-RANDOM
	else {
		uint8_t numOctaves = settings->numOctaves;
		ArpOctaveMode octaveMode = settings->octaveMode;
		ArpNoteMode noteMode = settings->noteMode;

		// NOTE
		bool goesReverseOnlyThisStep = false;
		bool changeOctave = false;
		bool changingOctaveDirection = false;
		if (noteMode == ArpNoteMode::RANDOM) {
			// Note: Random
			whichNoteCurrentlyOnPostArp = getRandom255() % numActiveNotes;
			if (randomNotesPlayedFromOctave >= numActiveNotes) {
				changeOctave = true;
			}
		}
		else {
			// TODO do here the walk
			if (noteMode == ArpNoteMode::WALK1 || noteMode == ArpNoteMode::WALK2 || noteMode == ArpNoteMode::WALK3) {
				// Test if we need to invert direction

				// Probability of going forward is 50%
				uint8_t backwardsLimit = 64; // Normal: Walk2 (25% probability)
				uint8_t stayLimit = 128;     // Normal: Walk2 (25% probability)
				if (noteMode == ArpNoteMode::WALK3) {
					// Probability of going forward is 60%
					backwardsLimit = 51; // Fast: Walk3 (20% probability)
					stayLimit = 102;     // Fast: Walk3 (20% probability)
				}
				else if (noteMode == ArpNoteMode::WALK1) {
					// Probability of going forward is 40%
					backwardsLimit = 77; // Slow: Walk3 (30% probability)
					stayLimit = 154;     // Slow: Walk3 (30% probability)
				}

				uint8_t dice = getRandom255();
				if (dice < backwardsLimit) {
					// Go back one step
					goesReverseOnlyThisStep = true;
					noteMode = ArpNoteMode::DOWN; // Momentarily fool it to think it must go down
					if (octaveMode == ArpOctaveMode::UP) {
						octaveMode = ArpOctaveMode::DOWN;
					}
					else if (octaveMode == ArpOctaveMode::DOWN) {
						octaveMode = ArpOctaveMode::UP;
					}
					currentDirection = -currentDirection;             // Revert note direction just this step
					currentOctaveDirection = -currentOctaveDirection; // Revert octave direction just this step
				}
				else if (dice < stayLimit) {
					// Same step
					// Don't change anything
					return;
				}
				// dice >= 128 && dice < 256 (50% probability), just play normally
			}
			whichNoteCurrentlyOnPostArp += currentDirection;

			// If reached top of notes (so current direction must be up)
			if (whichNoteCurrentlyOnPostArp >= numActiveNotes) {
				changingOctaveDirection = (int32_t)currentOctave >= numOctaves - 1 && noteMode != ArpNoteMode::UP_DOWN
				                          && noteMode != ArpNoteMode::RANDOM && octaveMode == ArpOctaveMode::ALTERNATE;
				if (changingOctaveDirection) {
					// Now go down (without repeating)
					currentDirection = -1;
					whichNoteCurrentlyOnPostArp = numActiveNotes - 2;
				}
				else if (noteMode == ArpNoteMode::UP_DOWN) {
					// Now go down (repeating note)
					currentDirection = -1;
					whichNoteCurrentlyOnPostArp = numActiveNotes - 1;
				}
				else { // Up or AsPlayed
					// Start on next octave first note
					whichNoteCurrentlyOnPostArp = 0;
					changeOctave = true;
				}
			}
			// Or, if reached bottom of notes (so current direction must be down)
			else if (whichNoteCurrentlyOnPostArp < 0) {
				changingOctaveDirection = (int32_t)currentOctave <= 0 && noteMode != ArpNoteMode::UP_DOWN
				                          && noteMode != ArpNoteMode::RANDOM && octaveMode == ArpOctaveMode::ALTERNATE;
				if (changingOctaveDirection) {
					// Now go up
					currentDirection = 1;
					whichNoteCurrentlyOnPostArp = 1;
				}
				else if (noteMode == ArpNoteMode::UP_DOWN) { // UpDown
					// Start on next octave first note
					whichNoteCurrentlyOnPostArp = 0;
					currentDirection = 1;
					changeOctave = true;
				}
				else { // Down
					whichNoteCurrentlyOnPostArp = numActiveNotes - 1;
					changeOctave = true;
				}
			}
		}

		// OCTAVE
		if (changingOctaveDirection) {
			currentOctaveDirection = currentOctaveDirection == -1 ? 1 : -1;
		}
		if (changeOctave) {
			randomNotesPlayedFromOctave = 0; // reset this in any case
			if (numOctaves == 1) {
				currentOctave = 0;
				currentOctaveDirection = 1;
			}
			else if (octaveMode == ArpOctaveMode::RANDOM) {
				currentOctave = getRandom255() % numOctaves;
				currentOctaveDirection = 1;
			}
			else if (octaveMode == ArpOctaveMode::UP_DOWN || octaveMode == ArpOctaveMode::ALTERNATE) {
				currentOctave += currentOctaveDirection;
				if (currentOctave > numOctaves - 1) {
					// Now go down
					currentOctaveDirection = -1;
					if (octaveMode == ArpOctaveMode::ALTERNATE) {
						currentOctave = numOctaves - 2;
					}
					else {
						currentOctave = numOctaves - 1;
					}
				}
				else if (currentOctave < 0) {
					// Now go up
					currentOctaveDirection = 1;
					if (octaveMode == ArpOctaveMode::ALTERNATE) {
						currentOctave = 1;
					}
					else {
						currentOctave = 0;
					}
				}
			}
			else {
				// Have to reset this, in case the user changed the setting.
				currentOctaveDirection = (octaveMode == ArpOctaveMode::DOWN) ? -1 : 1;
				currentOctave += currentOctaveDirection;
				if (currentOctave >= numOctaves) {
					currentOctave = 0;
				}
				else if (currentOctave < 0) {
					currentOctave = numOctaves - 1;
				}
			}
		}
		if (goesReverseOnlyThisStep) {
			// Restore normal directions for next step calculation
			currentDirection = -currentDirection;
			currentOctaveDirection = -currentOctaveDirection;
		}
	}
}

// Set initial values for note and octave
void ArpeggiatorBase::setInitialNoteAndOctave(ArpeggiatorSettings* settings, uint8_t numActiveNotes) {
	// NOTE
	if (settings->noteMode == ArpNoteMode::RANDOM) {
		// Note: Random
		whichNoteCurrentlyOnPostArp = getRandom255() % numActiveNotes;
		currentDirection = 1;
	}
	else if (settings->noteMode == ArpNoteMode::DOWN) {
		// Note: Down
		whichNoteCurrentlyOnPostArp = numActiveNotes - 1;
		currentDirection = -1;
	}
	else {
		// Note: Up or Up&Down
		whichNoteCurrentlyOnPostArp = 0;
		currentDirection = 1;
	}

	// OCTAVE
	if (settings->octaveMode == ArpOctaveMode::RANDOM) {
		// Octave: Random
		currentOctave = getRandom255() % settings->numOctaves;
		currentOctaveDirection = 1;
	}
	else if (settings->octaveMode == ArpOctaveMode::DOWN
	         || (settings->octaveMode == ArpOctaveMode::ALTERNATE && settings->noteMode == ArpNoteMode::DOWN)) {
		// Octave: Down or Alternate (with note down)
		currentOctave = settings->numOctaves - 1;
		currentOctaveDirection = -1;
	}
	else {
		// Octave: Up or Up&Down or Alternate (with note up)
		currentOctave = 0;
		currentOctaveDirection = 1;
	}
}

// Call whenever `notes` changes. Only records the pattern to use: see notesByPatternStale.
void Arpeggiator::rearrangePatterntArpNotes(ArpeggiatorSettings* settings) {
	if (settings != nullptr) {
		notePatternForRebuild = settings->notePattern;
	}
	notesByPatternStale = true;
}

void Arpeggiator::rebuildNotesByPatternIfStale() {
	if (!notesByPatternStale) {
		return;
	}
	notesByPatternStale = false;
	// Wipe the array
	notesByPattern.empty();
	// Add again the note codes in the order dictated by the pattern
	Error error;
	uint32_t notesByPatternIndex;
	int32_t numNotes = notes.getNumElements();
	for (uint32_t i = 0; i < numNotes; i++) {
		notesByPatternIndex = std::min((uint32_t)notePatternForRebuild[std::min(i, PATTERN_MAX_BUFFER_SIZE - 1)], i);
		// insert at the position in the array indicated by the pattern
		error = notesByPattern.insertAtIndex(notesByPatternIndex);
		if (error != Error::NONE) {
			continue;
		}
		// Save arpNote
		ArpNote* arpNote = (ArpNote*)notes.getElementAddress(i);
		ArpJustNoteCode* arpByPatternNote = (ArpJustNoteCode*)notesByPattern.getElementAddress(notesByPatternIndex);
		arpByPatternNote->noteCode = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)];
	}
}
void Arpeggiator::switchNoteOn(ArpeggiatorSettings* settings, ArpParams const& arpParams,
                               ArpReturnInstruction* instruction, bool isRatchet) {
	// Get params
	uint32_t maxSequenceLength = computeCurrentValueForUnsignedMenuItem(arpParams.sequenceLength());
	uint32_t rhythm = computeCurrentValueForUnsignedMenuItem(arpParams.rhythm());

	// Probabilities
	bool shouldCarryOnRhythmNote;
	bool shouldPlayNote;
	bool shouldPlayBassNote;
	bool shouldPlayRandomStep;
	bool shouldPlayReverseNote;
	bool shouldPlayChordNote;

	// Execute all the step calculations
	uint8_t numActiveNotes = (uint8_t)notes.getNumElements();
	executeArpStep(settings, arpParams, numActiveNotes, isRatchet, maxSequenceLength, rhythm, &shouldCarryOnRhythmNote,
	               &shouldPlayNote, &shouldPlayBassNote, &shouldPlayRandomStep, &shouldPlayReverseNote,
	               &shouldPlayChordNote);

	// Clamp the index to real range
	whichNoteCurrentlyOnPostArp = std::clamp<int16_t>(whichNoteCurrentlyOnPostArp, 0, notes.getNumElements() - 1);

	ArpNote* arpNote;
	if (shouldPlayBassNote) {
		// Bass note
		arpNote = (ArpNote*)notes.getElementAddress(0);
	}
	else if (shouldPlayRandomStep) {
		// Random step
		arpNote = (ArpNote*)notes.getElementAddress(getRandom255() % numActiveNotes);
	}
	else if (settings->noteMode == ArpNoteMode::AS_PLAYED) {
		// As played
		ArpJustNoteCode* arpAsPlayedNote =
		    (ArpJustNoteCode*)notesAsPlayed.getElementAddress(whichNoteCurrentlyOnPostArp);
		int32_t notesKey = notes.search(arpAsPlayedNote->noteCode, GREATER_OR_EQUAL);
		if (notesKey < notes.getNumElements()) [[likely]] {
			arpNote = (ArpNote*)notes.getElementAddress(notesKey);
		}
		else {
			// Very unlikely, but just in case
			arpNote = (ArpNote*)notes.getElementAddress(0);
		}
	}
	else if (settings->noteMode == ArpNoteMode::PATTERN) {
		// Defined-pattern step
		rebuildNotesByPatternIfStale();
		ArpJustNoteCode* arpByPatternNote =
		    (ArpJustNoteCode*)notesByPattern.getElementAddress(whichNoteCurrentlyOnPostArp);
		int32_t notesKey = notes.search(arpByPatternNote->noteCode, GREATER_OR_EQUAL);
		if (notesKey < notes.getNumElements()) [[likely]] {
			arpNote = (ArpNote*)notes.getElementAddress(notesKey);
		}
		else {
			// Very unlikely, but just in case
			arpNote = (ArpNote*)notes.getElementAddress(0);
		}
	}
	else {
		// Normal pattern step
		arpNote = (ArpNote*)notes.getElementAddress(whichNoteCurrentlyOnPostArp);
	}
	if (shouldCarryOnRhythmNote && shouldPlayNote) {
		// Set Gate as active
		gateCurrentlyActive = true;
		if (!isRatchet) {
			// Reset gate position (only for normal notes)
			gatePos = 0;
		}

		uint8_t velocity = arpNote->baseVelocity;

		if (settings->mpeVelocity != ArpMpeModSource::OFF) {
			// Check if we need to update velocity with some MPE value
			switch (settings->mpeVelocity) {
			case ArpMpeModSource::AFTERTOUCH:
				velocity = arpNote->mpeValues[util::to_underlying(Expression::Z_PRESSURE)] >> 8;
				break;
			case ArpMpeModSource::MPE_Y:
				velocity = arpNote->mpeValues[util::to_underlying(Expression::Y_SLIDE_TIMBRE)] >> 8;
				break;
			// explicit fallthrough case
			case ArpMpeModSource::OFF:;
			}
			// Fix base velocity if it's outside of MPE-controlled bounds
			if (velocity < MIN_MPE_MODULATED_VELOCITY) {
				velocity = MIN_MPE_MODULATED_VELOCITY;
			}
		}
		arpNote->baseVelocity = velocity;
		// Now apply velocity spread to the base velocity
		velocity = calculateSpreadVelocity(velocity, spreadVelocityForCurrentStep);
		arpNote->velocity = velocity;
		// Get current sequence note
		int16_t note = 0;
		if (shouldPlayBassNote) {
			// Bass note
			note = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)];
		}
		else if (shouldPlayRandomStep) {
			// Random step
			note = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)]
			       + (int16_t)(getRandom255() % settings->numOctaves) * 12;
		}
		else {
			// Normal pattern step
			int16_t diff = (int16_t)currentOctave * 12;
			if (spreadOctaveForCurrentStep != 0) {
				// Now apply octave spread to the base note
				diff = diff + spreadOctaveForCurrentStep * 12;
			}
			note = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] + diff;
		}
		// And fix it if out of bounds
		if (note < 0) {
			note = 0;
		}
		else if (note > 127) {
			note = 127;
		}

		arpNote->resetPostArpArrays();

		// Set the note(s) to be played
		arpNote->noteCodeOnPostArp[0] = note; // This is the main note, whether we play chord or not
		arpNote->noteStatus[0] = ArpNoteStatus::ARPEGGIATED;
		// Now get additional notes to be played
		const MusicalKey musical_key = currentSong->key;
		const int8_t degree = musical_key.degreeOf(note);
		if (shouldPlayChordNote && degree >= 0 && musical_key.modeNotes.count() >= 5) {
			// Play chord!
			// Limitation: we will only try to play chords for notes in the scale, and if scale has at least 5 notes
			const int8_t base_offset = musical_key.modeNotes[degree % musical_key.modeNotes.count()];
			const uint8_t num_additional_notes_in_chord =
			    std::min(3_i8, getRandomWeighted2BitsAmount(arpParams.chordPolyphony()));
			if (num_additional_notes_in_chord > 0) {
				std::array<int8_t, 3> degree_offsets = {0, 0, 0};
				switch (num_additional_notes_in_chord) {
				case 1:
					degree_offsets[0] = 4;
					break;
				case 2:
					degree_offsets[0] = 2;
					degree_offsets[1] = 4;
					break;
				case 3:
					degree_offsets[0] = 2;
					degree_offsets[1] = 4;
					degree_offsets[2] = 6;
					break;
				default:
					break;
				}
				for (uint32_t n = 1; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (n <= num_additional_notes_in_chord) {
						// Pick the note to be added
						int8_t target_offset =
						    musical_key.modeNotes[(degree + degree_offsets[n - 1]) % musical_key.modeNotes.count()];
						if (target_offset <= base_offset) {
							// If the note is lower than the base note, we need to add an octave
							target_offset += 12;
						}
						arpNote->noteCodeOnPostArp[n] = note + target_offset - base_offset;
						arpNote->noteStatus[n] = ArpNoteStatus::ARPEGGIATED;
					}
				}
			}
		}

		instruction->invertReversed = shouldPlayReverseNote;
		// The held note keeps ARPEGGIATED, for if the arp is switched off while it's held; the copy that's played now
		// is PLAYING
		anyArpeggiated = true;
		active_note = *arpNote;
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (active_note.noteStatus[n] == ArpNoteStatus::ARPEGGIATED) {
				active_note.noteStatus[n] = ArpNoteStatus::PLAYING;
			}
		}
		instruction->arpNoteOn = &active_note;
		active_note.sampleSyncLength = instruction->sampleSyncLengthOn;

		// If this is going to be a glide note, we need to flag it (not compatible with ratchets)
		if (isPlayGlideForCurrentStep && !isRatcheting) {
			glideOnNextNoteOff = true;
		}
	}
}

bool Arpeggiator::hasAnyInputNotesActive() {
	return notes.getNumElements();
}

bool ArpeggiatorForDrum::hasAnyInputNotesActive() {
	return active_note.velocity;
}

// Check arpeggiator is on before you call this.
// May switch notes on and/or off.
void ArpeggiatorBase::render(ArpeggiatorSettings* settings, ArpParams const& arpParams,
                             ArpReturnInstruction* instruction, int32_t numSamples, uint32_t gateThreshold,
                             uint32_t phaseIncrement) {
	if (settings->mode == ArpMode::OFF) {
		return;
	}
	if (!hasAnyInputNotesActive()) {
		// Safety net: with no notes held, nothing the arp switched on may stay on
		switchOffSoundingNotes(instruction);
		return;
	}

	uint32_t maxGate = 1 << 24;

	uint32_t gateThresholdSmall = gateThreshold >> 8;

	if (spreadGateForCurrentStep != 0) {
		// Apply spread to gate threshold
		int32_t signedGateThreshold = (int32_t)gateThresholdSmall;
		int32_t diff = 0;
		if (spreadGateForCurrentStep < 0) {
			// Reducing gate
			diff = -(multiply_32x32_rshift32((-spreadGateForCurrentStep) << 24, signedGateThreshold) << 1);
		}
		else {
			// Increasing gate
			diff = (multiply_32x32_rshift32(spreadGateForCurrentStep << 24, maxGate - signedGateThreshold) << 1);
		}
		signedGateThreshold = signedGateThreshold + diff;
		// And fix it if out of bounds
		if (signedGateThreshold < 0) {
			signedGateThreshold = 0;
		}
		else if (signedGateThreshold >= maxGate) {
			signedGateThreshold = maxGate - 1;
		}
		// Convert back to unsigned
		gateThresholdSmall = (uint32_t)signedGateThreshold;
	}

	if (isRatcheting) {
		// shorten gate in case we are ratcheting (with the calculated number of ratchet notes)
		gateThresholdSmall = gateThresholdSmall >> ratchetNotesMultiplier;
	}
	uint32_t maxGateForRatchet = maxGate >> ratchetNotesMultiplier;

	// NOLINTNEXTLINE(readability-identifier-naming): the existing name, kept
	bool syncedNow = (settings->syncLevel != SYNC_LEVEL_NONE && isClockActive());

	// If gatePos is far enough along that we at least want to switch off any note...
	if (gatePos >= ratchetNotesIndex * maxGateForRatchet + gateThresholdSmall) {
		switchAnyNoteOff(instruction);

		// If it's ratcheting and time for the next ratchet event
		if (isRatcheting && ratchetNotesIndex < ratchetNotesCount - 1
		    && gatePos >= (ratchetNotesIndex + 1) * maxGateForRatchet) {
			// Switch on next note in the ratchet
			switchNoteOn(settings, arpParams, instruction, true);
		}
		// And maybe (if not syncing) the gatePos is also far enough along that we also want to switch a normal
		// note on?
		else if (!syncedNow && gatePos >= maxGate) {
			switchNoteOn(settings, arpParams, instruction, false);
		}
	}
	if (!syncedNow) {
		gatePos &= (maxGate - 1);
	}

	gatePos += (phaseIncrement >> 8) * numSamples;
}

// Returns num ticks til we next want to come back here.
// May switch notes on and/or off.
int32_t ArpeggiatorBase::doTickForward(ArpeggiatorSettings* settings, ArpParams const& arpParams,
                                       ArpReturnInstruction* instruction, uint32_t clipCurrentPos,
                                       bool currentlyPlayingReversed) {
	if (clipCurrentPos == 0) {
		notesPlayedFromLockedRandomizer = 0;
	}

	// Hand back, one per tick, held notes the arp was playing before it was switched off
	if (takeNoteHeldThroughArpOff(settings, instruction)) {
		return 0;
	}
	// Make sure we actually intended to sync
	if (settings->mode == ArpMode::OFF || (settings->syncLevel == 0u)) {
		return 2147483647;
	}
	// NOLINTNEXTLINE(readability-identifier-naming): the existing name, kept
	uint32_t ticksPerPeriod = settings->getTicksPerPeriod();

	int32_t howFarIntoPeriod = clipCurrentPos % ticksPerPeriod;

	if (!howFarIntoPeriod) {
		if (hasAnyInputNotesActive()) {
			switchAnyNoteOff(instruction);
			instruction->sampleSyncLengthOn = ticksPerPeriod; // Overwrite this
			switchNoteOn(settings, arpParams, instruction, false);
		}
		howFarIntoPeriod = ticksPerPeriod;
	}
	else {
		if (!currentlyPlayingReversed) {
			howFarIntoPeriod = ticksPerPeriod - howFarIntoPeriod;
		}
	}
	return howFarIntoPeriod; // Normally we will have modified this variable above, and it no longer represents
	                         // what its name says.
}

uint32_t ArpeggiatorSettings::getTicksPerPeriod() const {
	uint32_t ticks_per_period = 3 << (9 - syncLevel);
	if (syncType == SYNC_TYPE_TRIPLET) {
		ticks_per_period = ticks_per_period * 2 / 3;
	}
	else if (syncType == SYNC_TYPE_DOTTED) {
		ticks_per_period = ticks_per_period * 3 / 2;
	}
	return ticks_per_period;
}

uint32_t ArpeggiatorSettings::getPhaseIncrement(int32_t arpRate) {
	uint32_t phaseIncrement;
	if (syncLevel == 0) {
		phaseIncrement = arpRate >> 5;
	}
	else {
		int32_t rightShiftAmount = 9 - syncLevel; // Will be max 0
		phaseIncrement =
		    playbackHandler
		        .getTimePerInternalTickInverse(); // multiply_32x32_rshift32(playbackHandler.getTimePerInternalTickInverse(),
		                                          // arpRate);
		phaseIncrement >>= rightShiftAmount;

		if (syncType == SYNC_TYPE_TRIPLET) {
			phaseIncrement = phaseIncrement * 3 / 2;
		}
		else if (syncType == SYNC_TYPE_DOTTED) {
			phaseIncrement = phaseIncrement * 2 / 3;
		}
	}
	return phaseIncrement;
}

void ArpeggiatorSettings::cloneFrom(ArpeggiatorSettings const* other) {
	// Static params
	preset = other->preset;
	mode = other->mode;
	octaveMode = other->octaveMode;
	noteMode = other->noteMode;
	chordTypeIndex = other->chordTypeIndex;
	numOctaves = other->numOctaves;
	numStepRepeats = other->numStepRepeats;
	includeInKitArp = other->includeInKitArp;
	randomizerLock = other->randomizerLock;
	syncType = other->syncType;
	syncLevel = other->syncLevel;
	mpeVelocity = other->mpeVelocity;
	// Automatable params
	rate = other->rate;
	nonAudioParams = other->nonAudioParams;
}

bool ArpeggiatorSettings::readCommonTagsFromFile(Deserializer& reader, char const* tagName,
                                                 Song* songToConvertSyncLevel) {
	if (!strcmp(tagName, "numOctaves")) {
		numOctaves = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "stepRepeat")) {
		numStepRepeats = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "kitArp")) {
		includeInKitArp = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "randomizerLock")) {
		randomizerLock = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lastLockedNoteProb")) {
		lastLockedNoteProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedNoteProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedNoteProbabilityValues.data(),
		                                                 lockedNoteProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedBassProb")) {
		lastLockedBassProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedBassProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedBassProbabilityValues.data(),
		                                                 lockedBassProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedSwapProb")) {
		lastLockedSwapProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedSwapProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedSwapProbabilityValues.data(),
		                                                 lockedSwapProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedGlideProb")) {
		lastLockedGlideProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedGlideProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedGlideProbabilityValues.data(),
		                                                 lockedGlideProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedReverseProb")) {
		lastLockedReverseProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedReverseProbArray") || !strcmp(tagName, "lockeReverseProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedReverseProbabilityValues.data(),
		                                                 lockedReverseProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedChordProb")) {
		lastLockedChordProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedChordProbArray") || !strcmp(tagName, "lockeChordProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedChordProbabilityValues.data(),
		                                                 lockedChordProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedRatchetProb")) {
		lastLockedRatchetProbabilityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedRatchetProbArray") || !strcmp(tagName, "lockeRatchetProbArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedRatchetProbabilityValues.data(),
		                                                 lockedRatchetProbabilityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedVelocitySpread")) {
		lastLockedSpreadVelocityParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedVelocitySpreadArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedSpreadVelocityValues.data(),
		                                                 lockedSpreadVelocityValues.size());
	}
	else if (!strcmp(tagName, "lastLockedGateSpread")) {
		lastLockedSpreadGateParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedGateSpreadArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedSpreadGateValues.data(),
		                                                 lockedSpreadGateValues.size());
	}
	else if (!strcmp(tagName, "lastLockedOctaveSpread")) {
		lastLockedSpreadOctaveParameterValue = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "lockedOctaveSpreadArray")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)lockedSpreadOctaveValues.data(),
		                                                 lockedSpreadOctaveValues.size());
	}
	else if (!strcmp(tagName, "notePattern")) {
		int len = reader.readTagOrAttributeValueHexBytes((uint8_t*)notePattern.data(), notePattern.size());
	}
	else if (!strcmp(tagName, "syncLevel")) {
		if (songToConvertSyncLevel) {
			syncLevel = (SyncLevel)songToConvertSyncLevel->convertSyncLevelFromFileValueToInternalValue(
			    reader.readTagOrAttributeValueInt());
		}
		else {
			syncLevel = (SyncLevel)reader.readTagOrAttributeValueInt();
		}
	}
	else if (!strcmp(tagName, "syncType")) {
		syncType = (SyncType)reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "mode")) {
		if (song_firmware_version < FirmwareVersion::community({1, 1, 0})) {
			// Import the old "mode" into the new splitted params "arpMode", "noteMode", and "octaveMode
			// but only if the new params are not already read and set,
			// that is, if we detect they have a value other than default
			OldArpMode oldMode = stringToOldArpMode(reader.readTagOrAttributeValue());
			if (mode == ArpMode::OFF && noteMode == ArpNoteMode::UP && octaveMode == ArpOctaveMode::UP) {
				mode = oldModeToArpMode(oldMode);
				noteMode = oldModeToArpNoteMode(oldMode);
				octaveMode = oldModeToArpOctaveMode(oldMode);
				updatePresetFromCurrentSettings();
			}
		}
	}
	else if (!strcmp(tagName, "arpMode")) {
		mode = stringToArpMode(reader.readTagOrAttributeValue());
		updatePresetFromCurrentSettings();
	}
	else if (!strcmp(tagName, "octaveMode")) {
		octaveMode = stringToArpOctaveMode(reader.readTagOrAttributeValue());
		updatePresetFromCurrentSettings();
	}
	else if (!strcmp(tagName, "chordType")) {
		uint8_t value = (uint8_t)reader.readTagOrAttributeValueInt();
		if (value >= 0 && value < MAX_CHORD_TYPES) {
			chordTypeIndex = value;
		}
	}
	else if (!strcmp(tagName, "noteMode")) {
		noteMode = stringToArpNoteMode(reader.readTagOrAttributeValue());
		updatePresetFromCurrentSettings();
	}
	else if (!strcmp(tagName, "mpeVelocity")) {
		mpeVelocity = stringToArpMpeModSource(reader.readTagOrAttributeValue());
	}
	else {
		return false;
	}

	reader.exitTag(tagName);
	return true;
}

bool ArpeggiatorSettings::readNonAudioTagsFromFile(Deserializer& reader, char const* tagName) {
	if (!strcmp(tagName, "rate")) {
		rate = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "gate")) {
		nonAudioParam(params::UNPATCHED_ARP_GATE) = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "noteProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_NOTE_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "bassProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_BASS_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "swapProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_SWAP_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "glideProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_GLIDE_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "reverseProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_REVERSE_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "chordProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_CHORD_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "ratchetProbability")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_RATCHET_PROBABILITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "ratchetAmount")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_RATCHET_AMOUNT,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "sequenceLength")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_SEQUENCE_LENGTH,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "chordPolyphony")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_CHORD_POLYPHONY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "rhythm")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_RHYTHM,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "spreadVelocity")) {
		setNonAudioParamUnsigned(params::UNPATCHED_SPREAD_VELOCITY,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "spreadGate")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_SPREAD_GATE,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else if (!strcmp(tagName, "spreadOctave")) {
		setNonAudioParamUnsigned(params::UNPATCHED_ARP_SPREAD_OCTAVE,
		                         static_cast<uint32_t>(reader.readTagOrAttributeValueInt()));
	}
	else {
		return false;
	}

	reader.exitTag(tagName);
	return true;
}

void ArpeggiatorSettings::writeCommonParamsToFile(Serializer& writer, Song* songToConvertSyncLevel) {
	writer.writeAttribute("mode", (char*)arpModeToString(mode));
	if (songToConvertSyncLevel) {
		writer.writeAbsoluteSyncLevelToFile(songToConvertSyncLevel, "syncLevel", syncLevel, true);
	}
	else {
		writer.writeAttribute("syncLevel", syncLevel, true);
	}
	writer.writeAttribute("numOctaves", numOctaves);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent
	// tag)
	if (songToConvertSyncLevel) {
		writer.writeSyncTypeToFile(songToConvertSyncLevel, "syncType", syncType, true);
	}
	else {
		writer.writeAttribute("syncType", syncType);
	}
	writer.writeAttribute("arpMode", (char*)arpModeToString(mode));
	writer.writeAttribute("chordType", chordTypeIndex);
	writer.writeAttribute("noteMode", (char*)arpNoteModeToString(noteMode));
	writer.writeAttribute("octaveMode", (char*)arpOctaveModeToString(octaveMode));
	writer.writeAttribute("mpeVelocity", (char*)arpMpeModSourceToString(mpeVelocity));
	writer.writeAttribute("stepRepeat", numStepRepeats);
	writer.writeAttribute("randomizerLock", randomizerLock);
	writer.writeAttribute("kitArp", includeInKitArp);

	// Note probability
	writer.writeAttribute("lastLockedNoteProb", lastLockedNoteProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedNoteProbArray", (uint8_t*)lockedNoteProbabilityValues.data(),
	                              lockedNoteProbabilityValues.size());
	// Bass probability
	writer.writeAttribute("lastLockedBassProb", lastLockedBassProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedBassProbArray", (uint8_t*)lockedBassProbabilityValues.data(),
	                              lockedBassProbabilityValues.size());
	// Swap probability
	writer.writeAttribute("lastLockedSwapProb", lastLockedSwapProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedSwapProbArray", (uint8_t*)lockedSwapProbabilityValues.data(),
	                              lockedSwapProbabilityValues.size());
	// Glide probability
	writer.writeAttribute("lastLockedGlideProb", lastLockedGlideProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedGlideProbArray", (uint8_t*)lockedGlideProbabilityValues.data(),
	                              lockedGlideProbabilityValues.size());
	// Reverse probability
	writer.writeAttribute("lastLockedReverseProb", lastLockedReverseProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedReverseProbArray", (uint8_t*)lockedReverseProbabilityValues.data(),
	                              lockedReverseProbabilityValues.size());
	// Chord probability
	writer.writeAttribute("lastLockedChordProb", lastLockedChordProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedChordProbArray", (uint8_t*)lockedChordProbabilityValues.data(),
	                              lockedChordProbabilityValues.size());
	// Ratchet probability
	writer.writeAttribute("lastLockedRatchetProb", lastLockedRatchetProbabilityParameterValue);
	writer.writeAttributeHexBytes("lockedRatchetProbArray", (uint8_t*)lockedRatchetProbabilityValues.data(),
	                              lockedRatchetProbabilityValues.size());
	// Spread velocity
	writer.writeAttribute("lastLockedVelocitySpread", lastLockedSpreadVelocityParameterValue);
	writer.writeAttributeHexBytes("lockedVelocitySpreadArray", (uint8_t*)lockedSpreadVelocityValues.data(),
	                              lockedSpreadVelocityValues.size());
	// Spread gate
	writer.writeAttribute("lastLockedGateSpread", lastLockedSpreadGateParameterValue);
	writer.writeAttributeHexBytes("lockedGateSpreadArray", (uint8_t*)lockedSpreadGateValues.data(),
	                              lockedSpreadGateValues.size());
	// Spread octave
	writer.writeAttribute("lastLockedOctaveSpread", lastLockedSpreadOctaveParameterValue);
	writer.writeAttributeHexBytes("lockedOctaveSpreadArray", (uint8_t*)lockedSpreadOctaveValues.data(),
	                              lockedSpreadOctaveValues.size());
	// Note pattern
	writer.writeAttributeHexBytes("notePattern", (uint8_t*)notePattern.data(), notePattern.size());
}

void ArpeggiatorSettings::writeNonAudioParamsToFile(Serializer& writer) {
	writer.writeAttribute("gate", nonAudioParam(params::UNPATCHED_ARP_GATE));
	writer.writeAttribute("rate", rate);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent
	// tag)
	writer.writeAttribute("noteProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_NOTE_PROBABILITY)));
	writer.writeAttribute("bassProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_BASS_PROBABILITY)));
	writer.writeAttribute("swapProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_SWAP_PROBABILITY)));
	writer.writeAttribute("glideProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_GLIDE_PROBABILITY)));
	writer.writeAttribute("reverseProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_REVERSE_PROBABILITY)));
	writer.writeAttribute("chordProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_CHORD_PROBABILITY)));
	writer.writeAttribute("ratchetProbability",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_RATCHET_PROBABILITY)));
	writer.writeAttribute("ratchetAmount",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_RATCHET_AMOUNT)));
	writer.writeAttribute("sequenceLength",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_SEQUENCE_LENGTH)));
	writer.writeAttribute("chordPolyphony",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_CHORD_POLYPHONY)));
	writer.writeAttribute("rhythm", static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_RHYTHM)));
	writer.writeAttribute("spreadVelocity",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_SPREAD_VELOCITY)));
	writer.writeAttribute("spreadGate", static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_SPREAD_GATE)));
	writer.writeAttribute("spreadOctave",
	                      static_cast<int32_t>(nonAudioParamUnsigned(params::UNPATCHED_ARP_SPREAD_OCTAVE)));
}

void ArpeggiatorSettings::generateNewNotePattern() {
	for (int32_t i = 0; i < PATTERN_MAX_BUFFER_SIZE; i++) {
		notePattern[i] = getRandom255() % (i + 1);
	}
}

void ArpeggiatorSettings::updatePresetFromCurrentSettings() {
	if (mode == ArpMode::OFF) {
		preset = ArpPreset::OFF;
	}
	else if (octaveMode == ArpOctaveMode::UP && noteMode == ArpNoteMode::UP) {
		preset = ArpPreset::UP;
	}
	else if (octaveMode == ArpOctaveMode::DOWN && noteMode == ArpNoteMode::DOWN) {
		preset = ArpPreset::DOWN;
	}
	else if (octaveMode == ArpOctaveMode::ALTERNATE && noteMode == ArpNoteMode::UP) {
		preset = ArpPreset::BOTH;
	}
	else if (octaveMode == ArpOctaveMode::RANDOM && noteMode == ArpNoteMode::RANDOM) {
		preset = ArpPreset::RANDOM;
	}
	else if (octaveMode == ArpOctaveMode::ALTERNATE && noteMode == ArpNoteMode::WALK2) {
		preset = ArpPreset::WALK;
	}
	else {
		preset = ArpPreset::CUSTOM;
	}
}

ArpParams ArpeggiatorSettings::ownParamsOf(ArpeggiatorSettings const* settings) {
	static constexpr std::array<int32_t, kNumArpParams> kDefaults = defaultNonAudioParams();
	return settings != nullptr ? settings->ownParams() : ArpParams(kDefaults.data());
}

ArpParams ArpParams::of(ParamManager& paramManager, bool forKit) {
	ParamRenderValues values = paramManager.unpatchedRenderValues();
#ifdef PARAMETER_RESOLVED_VERIFY
	for (int32_t p = params::UNPATCHED_FIRST_ARP_PARAM; p < params::UNPATCHED_LAST_ARP_PARAM; ++p) {
		(void)values.get(p);
	}
#endif
	return ArpParams(values.from(params::UNPATCHED_FIRST_ARP_PARAM), forKit);
}

void ArpeggiatorSettings::updateSettingsFromCurrentPreset() {
	if (preset == ArpPreset::OFF) {
		mode = ArpMode::OFF;
	}
	else if (preset == ArpPreset::UP) {
		mode = ArpMode::ARP;
		octaveMode = ArpOctaveMode::UP;
		noteMode = ArpNoteMode::UP;
	}
	else if (preset == ArpPreset::DOWN) {
		mode = ArpMode::ARP;
		octaveMode = ArpOctaveMode::DOWN;
		noteMode = ArpNoteMode::DOWN;
	}
	else if (preset == ArpPreset::BOTH) {
		mode = ArpMode::ARP;
		octaveMode = ArpOctaveMode::ALTERNATE;
		noteMode = ArpNoteMode::UP;
	}
	else if (preset == ArpPreset::RANDOM) {
		mode = ArpMode::ARP;
		octaveMode = ArpOctaveMode::RANDOM;
		noteMode = ArpNoteMode::RANDOM;
	}
	else if (preset == ArpPreset::WALK) {
		mode = ArpMode::ARP;
		octaveMode = ArpOctaveMode::ALTERNATE;
		noteMode = ArpNoteMode::WALK2;
	}
	else if (preset == ArpPreset::CUSTOM) {
		mode = ArpMode::ARP;
		// Although CUSTOM has octaveMode and noteMode freely setable, when we select CUSTOM from the preset
		// menu shortcut, we can provide here some default starting settings that user can change later with the
		// menus.
		octaveMode = ArpOctaveMode::UP;
		noteMode = ArpNoteMode::UP;
	}
}
