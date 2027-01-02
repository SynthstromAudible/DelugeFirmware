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

#include "model/song/song.h"
#include "definitions_cxx.hpp"
#include "drivers/usb/usb_audio.h"
#include "dsp/reverb/reverb.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/note_clipboard.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_engine.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_clip_existence.h"
#include "model/global_effectable/output_stage_gain.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/note/note_lock_playback.h"
#include "model/sample/sample_recorder.h"
#include "model/scale/accidentals.h"
#include "model/scale/preset_scales.h"
#include "model/scale/scale_change.h"
#include "model/scale/scale_degrees.h"
#include "model/scale/utils.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/clip_iterators.h"
#include "model/voice/voice_sample.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/tempo.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/lookuptables/lookuptables.h"
#include "util/try.h"
#include <array>
#include <cmath>
#include <cstring>
#include <hid/buttons.h>
#include <new>
#include <stdint.h>

extern "C" {}

namespace params = deluge::modulation::params;

/// Do not call in static/global constructors, song won't exist yet
Clip* getCurrentClip() {
	return currentSong->getCurrentClip();
}

/// Do not call in static/global constructors, song won't exist yet
InstrumentClip* getCurrentInstrumentClip() {
	Clip* currentClip = currentSong->getCurrentClip();
	if (currentClip->type == ClipType::INSTRUMENT) {
		return (InstrumentClip*)currentClip;
	}
	return nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
AudioClip* getCurrentAudioClip() {
	Clip* currentClip = currentSong->getCurrentClip();
	if (currentClip->type == ClipType::AUDIO) {
		return (AudioClip*)currentClip;
	}
	return nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
Output* getCurrentOutput() {
	return currentSong->getCurrentClip()->output;
}

/// Do not call in static/global constructors, song won't exist yet
Kit* getCurrentKit() {
	Clip* currentClip = currentSong->getCurrentClip();
	if (currentClip->output->type == OutputType::KIT) {
		return static_cast<Kit*>(currentClip->output);
	}
	return nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
Instrument* getCurrentInstrument() {
	auto currentClip = currentSong->getCurrentClip();
	if (currentClip == nullptr) {
		return nullptr;
	}
	auto output = currentClip->output;
	if (output == nullptr) {
		return nullptr;
	}
	auto outputType = output->type;
	if (outputType == OutputType::AUDIO || outputType == OutputType::NONE) {
		return nullptr;
	}

	return static_cast<Instrument*>(output);
}

/// Do not call in static/global constructors, song won't exist yet
OutputType getCurrentOutputType() {
	return currentSong->getCurrentClip()->output->type;
}

using namespace deluge;
using deluge::accidentals::AccidentalHandling;

RGB Section::getColour() const {
	// Resolve the stored palette index, falling back safely if it is outside the palette.
	return defaultClipSectionColours[colour_index < kMaxNumSections ? colour_index : 0];
}

namespace {
// Restore the default palette mapping for new songs and old song files.
void resetSectionColours(Song& song) {
	// Start with the original section-number-to-colour mapping before any sections are moved.
	for (int32_t s = 0; s < kMaxNumSections; s++) {
		song.sections[s].colour_index = static_cast<uint8_t>(s);
	}
}

} // namespace

PLACE_SDRAM_TEXT Song::Song() : backedUpParamManagers(sizeof(BackedUpParamManager)) {
	resetSectionColours(*this);
	outputClipInstanceListIsCurrentlyInvalid = false;
	insideWorldTickMagnitude = FlashStorage::defaultMagnitude;
	insideWorldTickMagnitudeOffsetFromBPM = 0;
	syncScalingClip = nullptr;
	currentClip = nullptr;
	xScroll[NAVIGATION_CLIP] = 0;
	xScroll[NAVIGATION_ARRANGEMENT] = 0;
	xScrollForReturnToSongView = 0;

	xZoom[NAVIGATION_CLIP] = increaseMagnitude(kDefaultClipLength, insideWorldTickMagnitude - kDisplayWidthMagnitude);
	xZoom[NAVIGATION_ARRANGEMENT] = kDefaultArrangerZoom << insideWorldTickMagnitude;
	xZoomForReturnToSongView = xZoom[NAVIGATION_CLIP];

	tripletsOn = false;

	affectEntire = false;

	fillModeActive = false;

	key.modeNotes = presetScaleNotes[MAJOR_SCALE];
	disabledPresetScales = FlashStorage::defaultDisabledPresetScales;

	swingAmount = 0;

	swingInterval = FlashStorage::defaultSwingInterval;

	songViewYScroll = 1 - kDisplayHeight;
	arrangementYScroll = -kDisplayHeight;

	anyClipsSoloing = false;
	anyOutputsSoloingInArrangement = false;

	firstOutput = nullptr;
	firstHibernatingInstrument = nullptr;
	hibernatingMIDIInstrument = nullptr;

	lastClipInstanceEnteredStartPos = -1;
	arrangerAutoScrollModeActive = false;

	paramsInAutomationMode = false;

	// Setup reverb temp variables
	reverbRoomSize = (float)30 / 50;
	reverbDamp = (float)36 / 50;
	reverbHPF = 0;
	reverbLPF = (float)50 / 50;
	reverbWidth = 1;
	reverbPan = 0;
	reverbSidechainVolume = getParamFromUserValue(params::STATIC_SIDECHAIN_VOLUME, -1);
	reverbSidechainShape = -601295438;
	reverbSidechainSync = SYNC_LEVEL_8TH;
	model = deluge::dsp::Reverb::Model::MUTABLE;

	// setup base compressor gain to match 1.0
	globalEffectable.compressor.setBaseGain(0.85);

	// initialize automation arranger view variables
	lastSelectedParamID = params::kNoParamID;
	lastSelectedParamKind = params::Kind::NONE;
	lastSelectedParamShortcutX = kNoSelection;
	lastSelectedParamShortcutY = kNoSelection;
	lastSelectedParamArrayPosition = 0;
	// end initialize of automation arranger view variables

	masterTransposeInterval = 0;

	dirPath.set("SONGS");

	thresholdRecordingMode = FlashStorage::defaultThresholdRecordingMode;
}

Song::~Song() {
	deluge::gui::noteClipboard.songDestroyed(this);
	deluge::note_locks::liveEdits.disarmAllOf(this); // A held pad's uncommitted lock edits can't outlive their Song

	// Delete existing Clips, if any
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		if (!(c & 31)) { // Rohan: Exact number here not fine-tuned
			AudioEngine::routineWithClusterLoading();
		}

		Clip* clip = sessionClips.getClipAtIndex(c);
		deleteClipObject(clip, true, InstrumentRemoval::NONE);
	}

	for (int32_t c = 0; c < arrangementOnlyClips.getNumElements(); c++) {
		if (!(c & 31)) { // Rohan: Exact number here not fine-tuned
			AudioEngine::routineWithClusterLoading();
		}

		Clip* clip = arrangementOnlyClips.getClipAtIndex(c);
		deleteClipObject(clip, true, InstrumentRemoval::NONE);
	}

	AudioEngine::logAction("s4");
	AudioEngine::routineWithClusterLoading();

	// Free all ParamManagers which are backed up. The actual vector memory containing all the BackedUpParamManager
	// objects will be freed by the Vector destructor
	deleteAllBackedUpParamManagers(false); // Don't empty vector - its destructor will do that

	deleteAllOutputs(&firstOutput);
	deleteAllOutputs((Output**)&firstHibernatingInstrument);

	deleteHibernatingMIDIInstrument();
}

#include "gui/menu_item/integer_range.h"
#include "gui/menu_item/key_range.h"
#include "model/song/note_spelling.h"
#include "timers_interrupts/timers_interrupts.h"
namespace deluge::gui {
extern menu_item::IntegerRange defaultTempoMenu;
extern menu_item::IntegerRange defaultSwingAmountMenu;
extern menu_item::KeyRange defaultKeyMenu;
} // namespace deluge::gui
using deluge::gui::defaultKeyMenu;
using deluge::gui::defaultSwingAmountMenu;
using deluge::gui::defaultTempoMenu;

Clip* Song::getCurrentClip() {
	return currentClip;
}

// It's not super clear to me why this isn't done as part of the constructor.
PLACE_SDRAM_TEXT void Song::setupDefault() {
	inClipMinderViewOnLoad = true;

	seedRandom();

	setBPM(defaultTempoMenu.getRandomValueInRange(), false);
	swingAmount = defaultSwingAmountMenu.getRandomValueInRange() - 50;
	key.rootNote = defaultKeyMenu.getRandomValueInRange();

	// Do scale
	disabledPresetScales = FlashStorage::defaultDisabledPresetScales;
	ensureNotAllPresetScalesDisabled(disabledPresetScales);
	Scale whichScale = flashStorageCodeToScale(FlashStorage::defaultScale);
	if (whichScale == RANDOM_SCALE) {
		do {
			whichScale = static_cast<Scale>(random(LAST_PRESET_SCALE));
		} while (disabledPresetScales[whichScale]);
	}
	else if (whichScale > LAST_PRESET_SCALE) {
		// Both USER_SCALE and NO_SCALE, and any bogus values. Same handling for different reasons.
		//
		// - USER_SCALE isn't yet stored, so though you can set it as default, we can't
		//   activate it.
		//
		// - for NO_SCALE *song* still needs a scale.
		//
		// - bogus values just need ignoring
		whichScale = MAJOR_SCALE;
	}

	// Whichever scale we ended up with, make sure it's enabled.
	disabledPresetScales[whichScale] = false;

	key.modeNotes = presetScaleNotes[whichScale];

	thresholdRecordingMode = FlashStorage::defaultThresholdRecordingMode;
	globalEffectable.bindPresetValues(&paramManager);
}

void Song::deleteAllOutputs(Output** prevPointer) {

	while (*prevPointer) {
		AudioEngine::logAction("s6");
		AudioEngine::routineWithClusterLoading();
		Output* toDelete = *prevPointer;
		*prevPointer = toDelete->next;

		// toDelete is already unlinked, so this only visits outputs that are still alive
		clearRecordingFromReferencesTo(toDelete);

		void* toDealloc = dynamic_cast<void*>(toDelete);
		toDelete->~Output();
		delugeDealloc(toDealloc);
	}
}

void Song::deleteAllBackedUpParamManagers(bool shouldAlsoEmptyVector) {
	for (int32_t i = 0; i < backedUpParamManagers.getNumElements(); i++) {
		AudioEngine::routineWithClusterLoading();
		BackedUpParamManager* backedUp = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(i);

		backedUp->~BackedUpParamManager();
	}
	if (shouldAlsoEmptyVector) {
		backedUpParamManagers.empty();
	}
}

void Song::deleteAllBackedUpParamManagersWithClips() {

	// We'll aim to repeatedly find the longest runs possible of ones with Clips, to delete all in one go

	for (int32_t i = 0; i < backedUpParamManagers.getNumElements(); i++) {
		BackedUpParamManager* firstBackedUp = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(i);

		// If no Clip, just go onto the next
		if (!firstBackedUp->clip) {
			continue;
		}

		ModControllableAudio* modControllable = firstBackedUp->modControllable;
		int32_t searchedUpToAndIncluding = i;

keepSearchingForward:

		// If still here, this is the first one with a Clip for this ModControllable. Find the end of this
		// ModControllable's ones
		int32_t endIThisModControllable =
		    backedUpParamManagers.search((uint32_t)modControllable + 4, GREATER_OR_EQUAL,
		                                 searchedUpToAndIncluding + 1); // Search just by first word

		// But if that next one, for the next ModControllable, also has a Clip, we can just keep looking forwards
		// til we find one with no Clip
		if (endIThisModControllable < backedUpParamManagers.getNumElements()) {
			BackedUpParamManager* thisNextBackedUp =
			    (BackedUpParamManager*)backedUpParamManagers.getElementAddress(endIThisModControllable);
			if (thisNextBackedUp->clip) {
				modControllable = thisNextBackedUp->modControllable;
				searchedUpToAndIncluding = endIThisModControllable;
				goto keepSearchingForward;
			}
		}

		// Cool, we've found a big long run. Delete them
		for (int32_t j = i; j < endIThisModControllable; j++) {
			BackedUpParamManager* backedUp = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(j);

			AudioEngine::routineWithClusterLoading();

			backedUp->~BackedUpParamManager();
		}

		int32_t numToDelete = endIThisModControllable - i;

		backedUpParamManagers.deleteAtIndex(i, numToDelete);

		// i will increment, which is fine, cos we've already determined that the next element (if there is one) has
		// no Clip, so we can skip it
	}
}

bool Song::mayDoubleTempo() {
	return ((timePerTimerTickBig >> 33) > kMinTimePerTimerTick);
}

// Returns true if a Clip created
bool Song::ensureAtLeastOneSessionClip() {
	// If no Clips added, make just one blank one - we can't have none!
	if (sessionClips.getNumElements()) {
		return false;
	}

	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(InstrumentClip));
	if (!memory) {
		// Same as the Instrument allocation below - a Song must have a Clip, and there's no recovering this early
		display->displayError(Error::INSUFFICIENT_RAM);
		while (1) {}
	}
	InstrumentClip* firstClip = new (memory) InstrumentClip(this);

	if (sessionClips.insertClipAtIndex(firstClip, 0) != Error::NONE) {
		firstClip->~InstrumentClip();
		delugeDealloc(memory);
		display->displayError(Error::INSUFFICIENT_RAM);
		while (1) {}
	}

	firstClip->loopLength = kDefaultClipLength << insideWorldTickMagnitude;

	ParamManager newParamManager; // Deliberate don't set up.

	Instrument* newInstrument = nullptr;

	std::expected<FileItem*, Error> result;

	Error error;
	error = StorageManager::initSD(); // Still want this here?
	if (error != Error::NONE) {
		goto couldntLoad;
	}

	error = Browser::currentDir.set("SYNTHS");
	if (error != Error::NONE) {
		goto couldntLoad;
	}

	result = loadInstrumentPresetUI.findAnUnlaunchedPresetIncludingWithinSubfolders(nullptr, OutputType::SYNTH,
	                                                                                Availability::ANY);
	if (result) {
		String newPresetName;
		result.value()->getFilenameWithoutExtension(&newPresetName);
		error =
		    StorageManager::loadInstrumentFromFile(this, firstClip, OutputType::SYNTH, false, &newInstrument,
		                                           &result.value()->filePointer, &newPresetName, &Browser::currentDir);

		Browser::emptyFileItems();
		if (error != Error::NONE) {
			goto couldntLoad;
		}
	}
	else {
couldntLoad:
		newInstrument = StorageManager::createNewInstrument(OutputType::SYNTH, &newParamManager);

		// TODO: Clean this up and get rid of infinite loop traps (proper error recovery)

		// If that failed (really unlikely) we're really screwed
		if (!newInstrument) {
			display->displayError(Error::INSUFFICIENT_RAM);
			while (1) {}
		}

		error = newInstrument->dirPath.set("SYNTHS");
		if (error != Error::NONE) {
			display->displayError(error);
			while (1) {}
		}

		error = newInstrument->name.set("0");
		if (error != Error::NONE) {
			display->displayError(error);
			while (1) {}
		}

		((SoundInstrument*)newInstrument)->setupAsNewSynth(&newParamManager);
		display->displayError(error); // E.g. show the CARD error.
	}

	newInstrument->loadAllAudioFiles(true);

	firstClip->setAudioInstrument(newInstrument, this, true, &newParamManager);
	// TODO: error checking?
	addOutput(newInstrument);

	currentClip = firstClip;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(firstClip);

	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == &session) {
		session.reSyncClip(modelStackWithTimelineCounter, true);
	}

	newInstrument->setActiveClip(modelStackWithTimelineCounter);

	return true;
}

/* Chromatic or in-key transposition.
   If chromatic == true, offset is measured in semitones.
   if not, offset is measured in steps in the current modeNotes array.
   */
void Song::transposeAllScaleModeClips(int32_t offset, bool chromatic) {
	int32_t semitones;
	int32_t yNoteOnBottomRow, ys2;

	if (!chromatic) {
		int8_t octaves;
		int8_t rootIndex;
		MusicalKey oldKey = key;
		uint8_t noteCount = key.modeNotes.count();

		if (offset < 0) {
			octaves = ((offset + 1) / noteCount) - 1;
			rootIndex = ((offset + 1) % noteCount) + noteCount - 1;
		}
		else {
			octaves = (offset / noteCount);
			rootIndex = offset % noteCount;
		}
		int8_t newModeRoot = key.modeNotes[rootIndex];

		semitones = 12 * octaves + newModeRoot;
		rotateMusicalMode(offset, semitones);

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

		MusicalKey newKey = key;
		newKey.rootNote += semitones;

		ClipArray* clipArray = &sessionClips;
		for (uint8_t iClipTypes = 0; iClipTypes < 2; iClipTypes++) {
			if (iClipTypes == 1) {
				clipArray = &arrangementOnlyClips;
			}
			for (int32_t c = 0; c < clipArray->getNumElements(); c++) {
				Clip* clip = clipArray->getClipAtIndex(c);
				if (clip->type != ClipType::INSTRUMENT) {
					continue;
				}
				if (clip->output->type == OutputType::KIT) {
					continue;
				}

				InstrumentClip* instrumentClip = (InstrumentClip*)clip;
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
				    modelStack->addTimelineCounter(instrumentClip);
				if (instrumentClip->isScaleModeClip()) {
					if (clip->output->type == OutputType::MIDI_OUT
					    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
						// Must not transpose MIDI clips that are routed to transpose, ie note rows
						// stay exactly the same.
						// Just have to scroll the clip so that the change in song root note
						// does not visually move the notes on the grid.
						yNoteOnBottomRow = getYNoteFromYVisual(instrumentClip->yScroll, true, oldKey);
						instrumentClip->yScroll = getYVisualFromYNote(yNoteOnBottomRow, true, newKey);
					}
					else {
						instrumentClip->transpose(semitones, modelStackWithTimelineCounter);
					}
				}
			}
		}
		key = newKey;
	}
	else {
		semitones = offset;
		transposeAllScaleModeClips(semitones);
	}
}

void Song::transposeAllScaleModeClips(int32_t interval) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip->output->type == OutputType::KIT) {
			continue;
		}

		if (instrumentClip->isScaleModeClip()) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    modelStack->addTimelineCounter(instrumentClip);
			instrumentClip->transpose(interval, modelStackWithTimelineCounter);
		}
	}

	key.rootNote += interval;
}

bool Song::anyScaleModeClips() {
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip->isScaleModeClip()) {
			return true;
		}
	}
	return false;
}

NoteSet Song::notesInScaleModeClips() {
	NoteSet notes;
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip->isScaleModeClip()) {
			instrumentClip->seeWhatNotesWithinOctaveArePresent(notes, key);
		}
	}
	return notes;
}

NoteSet Song::anchorsInScaleModeClips(const MusicalKey& lineageKey, InstrumentClip* clipToSkip) {
	NoteSet notes;
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip != clipToSkip && instrumentClip->isScaleModeClip()) {
			instrumentClip->seeWhatAnchorsWithinOctaveArePresent(notes, key, lineageKey);
		}
	}
	return notes;
}

void Song::setRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor) {
	changeRootNote(newRootNote, clipToAvoidAdjustingScrollFor, nullptr);
}

void Song::setRootNoteForClipEnteringScaleMode(int32_t newRootNote, InstrumentClip* clip) {
	changeRootNote(newRootNote, clip, clip);
}

void Song::changeRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor,
                          InstrumentClip* clipEnteringScaleMode) {
	// Setting the new root affects interpretation of existing notes done by anchorsInScaleModeClips(),
	// so we need to do it before anything else.
	int32_t oldRootNote = key.rootNote;
	// Accidentals (notes outside the old key) must not influence the new scale
	MusicalKey oldKey = key;
	key.rootNote = newRootNote;

	int32_t oldNumModeNotes = key.modeNotes.count();
	NoteSet notesWithinOctavePresent = anchorsInScaleModeClips(oldKey, clipEnteringScaleMode);
	if (clipEnteringScaleMode) {
		// A clip entering scale mode takes on the key: its notes outside it become accidentals rather than changing
		// the scale. Judge them against the new root, as that's the key the clip is entering.
		clipEnteringScaleMode->seeWhatAnchorsWithinOctaveArePresent(notesWithinOctavePresent, key, key);
	}

	// We don't want to reuse "OTHER SCALE", we want the Deluge to guess a new scale.
	// Check if the previously set scale could fit the notes present in the clips
	// If so, we need no check at all, we can directly go back to previous scale safely. Entering scale mode keeps a
	// user scale too.
	bool previousScaleFits = (getCurrentScale() < NUM_PRESET_SCALES || clipEnteringScaleMode)
	                         && notesWithinOctavePresent.isSubsetOf(key.modeNotes);
	if (!previousScaleFits) {
		key.modeNotes = notesWithinOctavePresent.toImpliedScale();
		// If this is not a preset, save as the current user scale.
		if (isUserScale(key.modeNotes)) {
			userScaleNotes = key.modeNotes;
		}
	}

	// Adjust scroll for Clips with the scale. Crudely - not as high quality as happens for the Clip being processed
	// in enterScaleMode();
	int32_t numMoreNotes = (int32_t)key.modeNotes.count() - oldNumModeNotes;

	// Compensation for the change in root note itself
	int32_t rootNoteChange = key.rootNote - oldRootNote;
	int32_t rootNoteChangeEffect =
	    rootNoteChange * (12 - key.modeNotes.count())
	    / 12; // I wasn't quite sure whether this should use key.modeNotes.count() or oldNumModeNotes

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip != clipToAvoidAdjustingScrollFor && instrumentClip->isScaleModeClip()) {
			// Compensation for the change in number of mode notes
			int32_t oldScrollRelativeToRootNote = instrumentClip->yScroll - oldRootNote;
			int32_t numOctaves = oldScrollRelativeToRootNote / oldNumModeNotes;

			instrumentClip->yScroll += numMoreNotes * numOctaves + rootNoteChangeEffect;
		}
	}
}

/* Moves the intervals in the current modeNotes by some number of steps
    in a circular way. For example, starting in major
    and going up one step (change == 1) results in Dorian:
    major =             [0,2,4,5,7,9,11](12)
    intervals            [2 2 1 2 2 2  1]
    intervals rotated    [2 1 2 2 2 1  2]
    new mode (Dorian)=  [0,2,3,5,7,9,10](12)
    */
void Song::rotateMusicalMode(int8_t change, int32_t pendingTranspose) {
	int8_t j;
	int16_t newRoot;
	uint8_t noteCount = key.modeNotes.count();
	ScaleChange changes;
	changes.source = key.modeNotes;

	int8_t steps = (change % noteCount + noteCount) % noteCount;
	newRoot = key.modeNotes[steps];
	for (int8_t i = 0; i < noteCount; i++) {
		changes[i] = (key.modeNotes[(i + steps) % noteCount] - newRoot) - key.modeNotes[i];
		if (i >= noteCount - steps) {
			changes[i] += 12;
		}
	}

	changes.target = changes.applyTo(changes.source);
	replaceMusicalMode(changes, false, AccidentalHandling::FOLLOW_ANCHOR, pendingTranspose);
}

/* Changes the musical mode of all scale mode clips, by
   supplying an array of deltas in semitones */
void Song::replaceMusicalMode(const ScaleChange& changes, bool affectMIDITranspose,
                              AccidentalHandling accidentalHandling, int32_t pendingTranspose) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	bool rowsRestructured = false;
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (!affectMIDITranspose && instrumentClip->output->type == OutputType::MIDI_OUT
		    && ((NonAudioInstrument*)instrumentClip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
			// Must not transpose MIDI clips that are routed to transpose.
			continue;
		}
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);

		if (instrumentClip->replaceMusicalMode(changes, modelStackWithTimelineCounter, accidentalHandling,
		                                       pendingTranspose)) {
			rowsRestructured = true;
		}
	}

	if (rowsRestructured) {
		// Undo history from before this finds its notes by NoteRow, so it can't be reverted any more. This can run
		// from a sequenced transpose during playback, where deleting Actions isn't safe: they are only marked here.
		actionLogger.invalidateLogs();
	}

	key.modeNotes = changes.applyTo(key.modeNotes);
}

// Flattens or sharpens a given note-within-octave in the current scale
void Song::changeMusicalMode(uint8_t yVisualWithinOctave, int8_t change) {

	ScaleChange changes;
	changes.source = key.modeNotes;
	changes[yVisualWithinOctave] += change;
	changes.target = changes.applyTo(changes.source);

	replaceMusicalMode(changes, true, AccidentalHandling::KEEP_PITCH);
}

int32_t Song::getYVisualFromYNote(int32_t yNote, bool inKeyMode) {
	return getYVisualFromYNote(yNote, inKeyMode, key);
}

int32_t Song::getYVisualFromYNote(int32_t yNote, bool inKeyMode, const MusicalKey& key) {
	if (!inKeyMode) {
		return yNote;
	}
	int32_t yNoteRelativeToRoot = yNote - key.rootNote;
	int32_t yNoteWithinOctave = (uint16_t)(yNoteRelativeToRoot + 120) % 12;

	int32_t octave = (uint16_t)(yNoteRelativeToRoot + 120 - yNoteWithinOctave) / 12 - 10;

	int32_t yVisualWithinOctave = 0;
	for (int32_t i = 0; i < key.modeNotes.count() && key.modeNotes[i] <= yNoteWithinOctave; i++) {
		yVisualWithinOctave = i;
	}
	return yVisualWithinOctave + octave * key.modeNotes.count() + key.rootNote;
}

int32_t Song::incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, bool inKey) const {
	if (inKey) {
		return incrementYNoteInKey(yNote, increment, inOctave, key);
	}
	else {
		return incrementYNoteNoKey(yNote, increment, inOctave, key);
	}
}

// what if it's not in key?
int32_t Song::incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, const MusicalKey& key) {
	D_PRINTLN("Incrementing note %i by %i", yNote, increment);
	auto inc = std::clamp<int32_t>(increment, -1, 1);
	auto num_scale_notes = key.modeNotes.count();
	int32_t y_note_relative_to_root = yNote - key.rootNote;
	int32_t y_note_within_octave = (uint16_t)(y_note_relative_to_root + 120) % 12;

	int32_t octave = ((uint16_t)(y_note_relative_to_root + 120 - y_note_within_octave) / 12) - 10;
	int32_t y_visual_within_octave = 0;
	for (int32_t i = 0; i < num_scale_notes && key.modeNotes[i] <= y_note_within_octave; i++) {
		y_visual_within_octave = i;
	}
	auto old_mode_note = y_visual_within_octave;
	if (inOctave) {
		y_visual_within_octave = (y_visual_within_octave + inc) % num_scale_notes;
		if (y_visual_within_octave < 0) {
			y_visual_within_octave = y_visual_within_octave + num_scale_notes;
		}
	}
	else {
		y_visual_within_octave = y_visual_within_octave + inc;
		if (y_visual_within_octave >= num_scale_notes) {
			y_visual_within_octave = y_visual_within_octave - num_scale_notes;
			octave++;
		}
		else if (y_visual_within_octave < 0) {
			y_visual_within_octave = y_visual_within_octave + num_scale_notes;
			octave--;
		}
	}
	auto new_note = key.modeNotes[y_visual_within_octave] + (octave * 12) + key.rootNote;

	return new_note;
}

int32_t Song::incrementYNoteNoKey(int32_t yNote, int32_t increment, bool inOctave, const MusicalKey& key) {
	auto inc = std::clamp<int32_t>(increment, -1, 1);
	if (!inOctave) {
		return yNote + inc;
	}
	// e.g. chromatic (revisit if someone adds microtonal support)
	auto num_scale_notes = 12;
	int32_t y_note_relative_to_root = yNote - key.rootNote;
	int32_t y_note_within_octave = (uint16_t)(y_note_relative_to_root + 120) % 12;

	int32_t octave = ((uint16_t)(y_note_relative_to_root + 120 - y_note_within_octave) / 12) - 10;

	if (inOctave) {
		y_note_within_octave = (y_note_within_octave + inc) % num_scale_notes;
		if (y_note_within_octave < 0) {
			y_note_within_octave = y_note_within_octave + num_scale_notes;
		}
	}

	auto new_note = y_note_within_octave + (octave * 12) + key.rootNote;

	return new_note;
}

int32_t Song::getYNoteFromYVisual(int32_t yVisual, bool inKeyMode) {
	return getYNoteFromYVisual(yVisual, inKeyMode, key);
}

int32_t Song::getYNoteFromYVisual(int32_t yVisual, bool inKeyMode, const MusicalKey& key) {
	if (!inKeyMode) {
		return yVisual;
	}
	int32_t yVisualRelativeToRoot = yVisual - key.rootNote;
	int32_t yVisualWithinOctave = yVisualRelativeToRoot % key.modeNotes.count();
	if (yVisualWithinOctave < 0) {
		yVisualWithinOctave += key.modeNotes.count();
	}

	int32_t octave = (yVisualRelativeToRoot - yVisualWithinOctave) / key.modeNotes.count();

	int32_t yNoteWithinOctave = key.modeNotes[yVisualWithinOctave];
	return yNoteWithinOctave + octave * 12 + key.rootNote;
}

bool Song::mayMoveModeNote(int16_t yVisualWithinOctave, int8_t newOffset) {
	// If it's the root note and moving down, special criteria
	if (yVisualWithinOctave == 0 && newOffset == -1) {
		return (key.modeNotes[key.modeNotes.count() - 1]
		        < 11); // May ony move down if the top note in scale isn't directly below (at semitone 11)
	}

	else {
		return ((newOffset == 1 &&                          // We're moving up and
		         key.modeNotes[yVisualWithinOctave] < 11 && // We're not already at the top of the scale and
		         (yVisualWithinOctave == key.modeNotes.count() - 1
		          || // Either we're the top note, so don't need to check for a higher neighbour
		          key.modeNotes[yVisualWithinOctave + 1]
		              > key.modeNotes[yVisualWithinOctave] + 1) // Or the next note up has left us space to move up
		         )
		        || (newOffset == -1 && // We're moving down and
		            key.modeNotes[yVisualWithinOctave] > 1
		            && // We're not already at the bottom of the scale (apart from the root note) and
		            key.modeNotes[yVisualWithinOctave - 1]
		                < key.modeNotes[yVisualWithinOctave] - 1 // The next note down has left us space to move down
		            ));
	}
}

bool Song::areAllClipsInSectionPlaying(int32_t section) {
	if (getAnyClipsSoloing()) {
		return false;
	}

	for (int32_t l = 0; l < sessionClips.getNumElements(); l++) {
		Clip* clip = sessionClips.getClipAtIndex(l);
		if (clip->section == section && !isClipActive(clip)) {
			return false;
		}
	}

	return true;
}

uint32_t Song::getInputTickScale() {
	if (!syncScalingClip) {
		return 3;
	}
	uint32_t inputTickScale = syncScalingClip->loopLength;
	while (!(inputTickScale & 1)) {
		inputTickScale >>= 1;
	}
	return inputTickScale;
}

Clip* Song::getSyncScalingClip() {
	return syncScalingClip;
}

void Song::setInputTickScaleClip(Clip* clip) {
	uint32_t oldScale = getInputTickScale();
	syncScalingClip = clip;
	inputTickScalePotentiallyJustChanged(oldScale);
}

void Song::inputTickScalePotentiallyJustChanged(uint32_t oldScale) {
	uint32_t newScale = getInputTickScale();

	// Chances are we'll have to change the input tick magnitude to account for the magnitudinal difference between
	// say a 1-based and 9-based time
	if ((float)newScale * 1.41 < oldScale) {
		do {
			newScale *= 2;
			insideWorldTickMagnitude++;
			// insideWorldTickMagnitudeOffsetFromBPM--;
		} while ((float)newScale * 1.41 < oldScale);
	}

	else {
		while ((float)oldScale * 1.41 < newScale) {
			oldScale *= 2;
			insideWorldTickMagnitude--;
			// insideWorldTickMagnitudeOffsetFromBPM++;
		}
	}

	// We then do a very similar process again, to calculate insideWorldTickMagnitudeOffsetFromBPM in such a way
	// that, say, 8th-notes will always appear about the same length to the user

	oldScale = 3;
	newScale = getInputTickScale();
	insideWorldTickMagnitudeOffsetFromBPM = 0;

	if ((float)newScale * 1.41 < oldScale) {
		do {
			newScale *= 2;
			// insideWorldTickMagnitude++;
			insideWorldTickMagnitudeOffsetFromBPM--;
		} while ((float)newScale * 1.41 < oldScale);
	}

	else {
		while ((float)oldScale * 1.41 < newScale) {
			oldScale *= 2;
			// insideWorldTickMagnitude--;
			insideWorldTickMagnitudeOffsetFromBPM++;
		}
	}
}

// This is a little bit of an ugly hack - normally this is true, but we'll briefly set it to false while doing that
// "revert" that we do when (re)lengthening a Clip
bool allowResyncingDuringClipLengthChange = true;

void Song::changeFillMode(bool on) {
	fillModeActive = on;

	UI* root_ui = getRootUI();
	if (root_ui == &instrumentClipView) {
		// we peek fill notes when fill is held so need to re render rows
		uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	}

	if ((runtimeFeatureSettings.get(RuntimeFeatureSettingType::SyncScalingAction)
	     == RuntimeFeatureStateSyncScalingAction::Fill)) {
		indicator_leds::setLedState(IndicatorLED::SYNC_SCALING, on);
	}
}

void Song::loadNextSong() {
	loadSongUI.queueLoadNextSongIfAvailable(1);
}

// If action is NULL, that means this is being called as part of an undo, so don't do any extra stuff.
// Currently mayReSyncClip is only set to false in a call that happens when we've just finished recording that Clip.
void Song::setClipLength(Clip* clip, uint32_t newLength, Action* action, bool mayReSyncClip) {
	uint32_t oldLength = clip->loopLength;

	if (clip == syncScalingClip) {
		uint32_t oldScale = getInputTickScale();
		clip->loopLength = newLength;
		inputTickScalePotentiallyJustChanged(oldScale);
	}
	else {
		clip->loopLength = newLength;
	}

	if (action) {
		action->recordClipLengthChange(clip,
		                               oldLength); // Records just the simple fact that clip->length has changed
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, this)->addTimelineCounter(clip);

	if (newLength < oldLength) {
		clip->lengthChanged(modelStack, oldLength, action);
	}

	clip->output->clipLengthChanged(clip, oldLength);

	if (playbackHandler.isEitherClockActive() && isClipActive(clip)) {

		if (mayReSyncClip) {
			if (allowResyncingDuringClipLengthChange) {
				currentPlaybackMode->reSyncClip(modelStack, false,
				                                false); // Don't "resume" - we're going to do that below.
			}
		}
		else {
			playbackHandler.expectEvent(); // Is this maybe redundant now that Arranger has a reSyncClip()?
		}

		clip->resumePlayback(modelStack);
	}
}

void Song::doubleClipLength(InstrumentClip* clip, Action* action) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, this)->addTimelineCounter(clip);

	int32_t oldLength = clip->loopLength;

	uint32_t oldScale = getInputTickScale();

	clip->increaseLengthWithRepeats(modelStack, oldLength << 1, IndependentNoteRowLengthIncrease::DOUBLE, false,
	                                action);

	if (clip == syncScalingClip) {
		inputTickScalePotentiallyJustChanged(oldScale);
	}

	clip->output->clipLengthChanged(clip, oldLength);

	if (playbackHandler.isEitherClockActive() && isClipActive(clip)) {
		currentPlaybackMode->reSyncClip(modelStack);
	}
}

Clip* Song::getClipWithOutput(Output* output, bool mustBeActive, Clip* excludeClip) {

	// For each clip in session and arranger for specific Output
	int32_t numElements = sessionClips.getNumElements();
	bool doingArrangementClips = false;
	// TODO: This should be rewritten with AllClips as well, but it's less obvious
	// so leaving or later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = sessionClips.getClipAtIndex(c);
			if (clip->output != output) {
				continue;
			}
		}
		else {
			ClipInstance* clipInstance = output->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		if (clip == excludeClip) {
			continue;
		}

		if (mustBeActive && !isClipActive(clip)) {
			continue;
		}
		return clip;
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = output->clipInstances.getNumElements();
		goto traverseClips;
	}

	return nullptr;
}

Clip* Song::getSessionClipWithOutput(Output* output, int32_t requireSection, Clip* excludeClip, int32_t* clipIndex,
                                     bool excludePendingOverdubs) {

	// For each clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (clip->output == output) {
			if (clip == excludeClip) {
				continue;
			}
			if (requireSection != -1 && clip->section != requireSection) {
				continue;
			}
			if (excludePendingOverdubs && clip->isPendingOverdub) {
				continue;
			}

			if (clipIndex) {
				*clipIndex = c;
			}
			return clip;
		}
	}

	return nullptr;
}

Clip* Song::getNextSessionClipWithOutput(int32_t offset, Output* output, Clip* prevClip) {

	int32_t oldIndex = -1;
	if (prevClip) {
		// retrieve clip index
		oldIndex = sessionClips.getIndexForClip(prevClip);
	}
	// if we didn't retrieve a clip index, this is an arranger-only clip
	if (oldIndex == -1) {
		// turning select knob left
		if (offset < 0) {
			// use the highest available index
			// NOTE: resulting index is one-based
			oldIndex = sessionClips.getNumElements();
		}
	}

	int32_t newIndex = oldIndex;
	while (true) {
		// iterate index according to select knob direction
		newIndex += offset;
		// index out of bounds on either side returns NULL
		if (newIndex == -1 || newIndex == sessionClips.getNumElements()) {
			return nullptr;
		}
		// retrieve clip and return
		Clip* clip = sessionClips.getClipAtIndex(newIndex);
		if (clip->output == output) {
			return clip;
		}
	}
}

void Song::writeTemplateSong(const char* templatePath) {
	name.set("DEFAULT");
	Error error = StorageManager::createXMLFile(templatePath, smSerializer, false, false);
	if (error != Error::NONE) {
		return;
	}
	writeToFile();
	GetSerializer().closeFileAfterWriting(templatePath, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song\n",
	                                      "\n</song>\n");
}

void Song::writeToFile() {
	// Parameter edits from MIDI made while the song is written wait until it's written, so it holds the state it began
	// with.
	Output::SongWrite writing(this);

	setupClipIndexesForSaving();
	Serializer& writer = GetSerializer();
	writer.reset();
	if (!writeJsonFlag) {
		writer.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
	}
	writer.writeOpeningTagBeginning("song", true, false);

	writer.writeFirmwareVersion();
	// Songs hold their parameters in strings which earlier firmware doesn't read.
	writer.writeEarliestCompatibleFirmwareVersion("c1.4.0");

	writer.writeAttribute("previewNumPads", 144);
	writer.insertCommaIfNeeded();
	writer.write("\n");
	writer.printIndents();

	writer.writeTagNameAndSeperator("preview");
	writer.write("\"");

	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			for (int32_t colour = 0; colour < 3; colour++) {
				char buffer[3];
				byteToHex(PadLEDs::imageStore[y][x][colour], buffer);
				writer.write(buffer);
			}
		}
	}
	writer.write("\"");

	if (getRootUI() == &arrangerView) {
		writer.writeAttribute("inArrangementView", 1);
		goto weAreInArrangementEditorOrInClipInstance;
	}

	if (lastClipInstanceEnteredStartPos != -1) {
		writer.writeAttribute("currentTrackInstanceArrangementPos", lastClipInstanceEnteredStartPos);

weAreInArrangementEditorOrInClipInstance:
		writer.writeAttribute("xScrollSongView", xScrollForReturnToSongView);
		writer.writeAttribute("xZoomSongView", xZoomForReturnToSongView);
	}

	writer.writeAttribute("arrangementAutoScrollOn", arrangerAutoScrollModeActive);

	writer.writeAttribute("xScroll", xScroll[NAVIGATION_CLIP]);
	writer.writeAttribute("xZoom", xZoom[NAVIGATION_CLIP]);
	writer.writeAttribute("yScrollSongView", songViewYScroll);
	writer.writeAttribute("yScrollArrangementView", arrangementYScroll);
	writer.writeAttribute("xScrollArrangementView", xScroll[NAVIGATION_ARRANGEMENT]);
	writer.writeAttribute("xZoomArrangementView", xZoom[NAVIGATION_ARRANGEMENT]);
	writer.writeAttribute("timePerTimerTick", timePerTimerTickBig >> 32);
	writer.writeAttribute("timerTickFraction", (uint32_t)timePerTimerTickBig);
	writer.writeAttribute("rootNote", key.rootNote);
	writer.writeAttribute("inputTickMagnitude", getInputTickMagnitude());
	writer.writeAttribute("swingAmount", swingAmount);
	writer.writeAbsoluteSyncLevelToFile(this, "swingInterval", (SyncLevel)swingInterval, true);
	if (!timeSignature.isDefault()) {
		std::array<char, 64> text{};
		timeSignature.toString(text.data(), text.size());
		writer.writeAttribute("timeSignature", text.data());
	}

	if (tripletsOn) {
		writer.writeAttribute("tripletsLevel", tripletsLevel);
	}

	writer.writeAttribute("affectEntire", affectEntire);
	writer.writeAttribute("activeModFunction", globalEffectable.modKnobMode);

	if (lastSelectedParamID != params::kNoParamID) {
		writer.writeAttribute("lastSelectedParamID", lastSelectedParamID);
		writer.writeAttribute("lastSelectedParamKind", util::to_underlying(lastSelectedParamKind));
		writer.writeAttribute("lastSelectedParamShortcutX", lastSelectedParamShortcutX);
		writer.writeAttribute("lastSelectedParamShortcutY", lastSelectedParamShortcutY);
		writer.writeAttribute("lastSelectedParamArrayPosition", lastSelectedParamArrayPosition);
	}

	globalEffectable.writeAttributesToFile(writer, false);

	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeAttribute("songGridScrollX", songGridScrollX);
	writer.writeAttribute("songGridScrollY", songGridScrollY);
	writer.writeAttribute("sessionLayout", sessionLayout);
	writer.writeAttribute("loopSong", loopSong);
	if (arrangerLoop.start != 0 || arrangerLoop.end != 0) {
		writer.writeAttribute("arrangerLoopStart", arrangerLoop.start);
		writer.writeAttribute("arrangerLoopEnd", arrangerLoop.end);
	}
	if (!arrangerLoop.on) {
		writer.writeAttribute("arrangerLoopOn", arrangerLoop.on);
	}

	writer.writeOpeningTagEnd();
	// Attributes end

	writer.writeArrayStart("modeNotes");
	for (int32_t i = 0; i < key.modeNotes.count(); i++) {
		writer.writeTag("modeNote", key.modeNotes[i], true);
	}
	writer.writeArrayEnding("modeNotes");

	writer.writeOpeningTagBeginning("reverb");
	deluge::dsp::Reverb::Model model = AudioEngine::reverb.getModel();
	uint32_t roomSize = AudioEngine::reverb.getRoomSize() * (uint32_t)2147483648u;
	uint32_t damping = AudioEngine::reverb.getDamping() * (uint32_t)2147483648u;
	uint32_t width = AudioEngine::reverb.getWidth() * (uint32_t)2147483648u;
	uint32_t hpf = AudioEngine::reverb.getHPF() * (uint32_t)2147483648u;
	uint32_t lpf = AudioEngine::reverb.getLPF() * (uint32_t)2147483648u;

	roomSize = std::min(roomSize, (uint32_t)2147483647);
	damping = std::min(damping, (uint32_t)2147483647);
	width = std::min(width, (uint32_t)2147483647);
	hpf = std::min(hpf, (uint32_t)2147483647);
	lpf = std::min(lpf, (uint32_t)2147483647);

	writer.writeAttribute("roomSize", roomSize);
	writer.writeAttribute("dampening", damping);
	writer.writeAttribute("width", width);
	writer.writeAttribute("hpf", hpf);
	writer.writeAttribute("lpf", lpf);
	writer.writeAttribute("pan", AudioEngine::reverbPan);
	writer.writeAttribute("model", util::to_underlying(model));
	if (reverbSendUSBRouting != 0) {
		writer.writeAttribute("usbRouting", reverbSendUSBRouting);
	}
	writer.writeOpeningTagEnd();

	writer.writeOpeningTagBeginning("compressor");
	writer.writeAttribute("attack", AudioEngine::reverbSidechain.attack);
	writer.writeAttribute("release", AudioEngine::reverbSidechain.release);
	writer.writeAttribute("volume", AudioEngine::reverbSidechainVolume);
	writer.writeAttribute("shape", AudioEngine::reverbSidechainShape);
	writer.writeAttribute("syncLevel", AudioEngine::reverbSidechain.syncLevel);
	writer.closeTag();

	writer.writeClosingTag("reverb");

	globalEffectable.writeTagsToFile(writer, NULL, false);

	// Save the evaluated value and the separate song scalar metadata.
	int32_t* values_for_override = nullptr;

	writer.writeOpeningTagBeginning("songParams");
	GlobalEffectableForClip::writeParamAttributesToFile(writer, &paramManager, true, values_for_override);
	writer.writeOpeningTagEnd();
	GlobalEffectableForClip::writeParamTagsToFile(writer, &paramManager, true, values_for_override);
	writer.writeClosingTag("songParams");

	writer.writeArrayStart("instruments");
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->writeToFile(nullptr, this);
	}
	writer.writeArrayEnding("instruments");
	writer.writeArrayStart("sections");
	for (int32_t s = 0; s < kMaxNumSections; s++) {
		writer.writeOpeningTagBeginning("section", true);
		writer.writeAttribute("id", s, false);
		writer.writeAttribute("numRepeats", sections[s].num_repetitions, false);
		// Persist the colour independently of the section ID so reordering survives a reload.
		writer.writeAttribute("colour", sections[s].colour_index, false);
		if (sections[s].timeSignature.has_value()) {
			std::array<char, 64> text{};
			sections[s].timeSignature->toString(text.data(), text.size());
			writer.writeAttribute("timeSignature", text.data(), false);
		}
		if (sections[s].launchMIDICommand.containsSomething()) {
			// Annoyingly, I used one-off tag names here, rather than it conforming to what the LearnedMIDI
			// class now uses.
			writer.writeAttribute("midiCommandChannel", sections[s].launchMIDICommand.channelOrZone, false);
			writer.writeAttribute("midiCommandNote", sections[s].launchMIDICommand.noteOrCC, false);
			if (sections[s].launchMIDICommand.cable != nullptr) {
				writer.writeOpeningTagEnd();
				sections[s].launchMIDICommand.cable->writeReferenceToFile(writer, "midiCommandDevice");
				writer.writeClosingTag("section", true, true);
				continue; // We now don't need to close the tag.
			}
		}
		writer.closeTag(true);
	}
	writer.writeArrayEnding("sections");

	writer.writeArrayStart("sessionClips");
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);
		clip->writeToFile(writer, this);
	}
	writer.writeArrayEnding("sessionClips");

	if (arrangementOnlyClips.getNumElements()) {

		writer.writeArrayStart("arrangementOnlyTracks");
		for (int32_t c = 0; c < arrangementOnlyClips.getNumElements(); c++) {
			Clip* clip = arrangementOnlyClips.getClipAtIndex(c);
			if (clip->indexForSaving == Clip::kNotSaved) {
				continue; // Get rid of any redundant Clips. There shouldn't be any, but occasionally they somehow
				          // get left over. setupClipIndexesForSaving() gave them no index.
			}
			clip->writeToFile(writer, this);
		}
		writer.writeArrayEnding("arrangementOnlyTracks");
	}

	// Chord mem

	int maxChordPosToSave = 0;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (chordMemNoteCount[y] > 0) {
			maxChordPosToSave = y + 1;
		}
	}
	if (maxChordPosToSave > 0) {
		// some chords to save
		writer.writeArrayStart("chordMem");
		for (int32_t y = 0; y < maxChordPosToSave; y++) {
			writer.writeArrayStart("chord", true, true);
			for (int i = 0; i < chordMemNoteCount[y]; i++) {
				writer.writeOpeningTagBeginning("note", true);
				writer.writeAttribute("code", chordMem[y][i]);
				writer.closeTag(true);
			}
			writer.writeArrayEnding("chord", true, true);
		}
		writer.writeArrayEnding("chordMem");
	}

	// macros
	int maxSessionMacroToSave = 0;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (sessionMacros[y].kind != SessionMacroKind::NO_MACRO) {
			maxSessionMacroToSave = y + 1;
		}
	}
	if (maxSessionMacroToSave > 0) {
		// some macros to save
		writer.writeArrayStart("sessionMacros");
		for (int32_t y = 0; y < maxSessionMacroToSave; y++) {
			auto& m = sessionMacros[y];
			writer.writeOpeningTagBeginning("macro", true);
			switch (m.kind) {
			case CLIP_LAUNCH: {
				int32_t index = sessionClips.getIndexForClip(m.clip);
				if (index >= 0) {
					writer.writeAttribute("kind", "clip_launch");
					writer.writeAttribute("clip", index);
				}
				break;
			}
			case OUTPUT_CYCLE: {
				int32_t i = 0;
				Output* thisOutput;
				for (thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
					if (thisOutput == m.output) {
						break;
					}
					i++;
				}
				if (thisOutput != nullptr) {
					writer.writeAttribute("kind", "output_cycle");
					writer.writeAttribute("output", i);
				}
				break;
			}
			case SECTION:
				writer.writeAttribute("kind", "section");
				writer.writeAttribute("section", m.section);
				break;
			case NO_MACRO:
				break;
			// explicit fallthrough cases
			case NUM_KINDS:;
			}
			writer.closeTag(true);
		}
		writer.writeArrayEnding("sessionMacros");
	}

	// Scale stuff
	writer.writeOpeningTag("scales");
	writer.writeTag("userScale", userScaleNotes.toBits());
	writer.writeTag("disabledPresetScales", disabledPresetScales.to_ulong());
	writer.writeClosingTag("scales");

	writer.writeClosingTag("song", true, true);
}

Error Song::readFromFile(Deserializer& reader) {
	D_PRINTLN("DEBUG: readFromFile");

	outputClipInstanceListIsCurrentlyInvalid = true;

	D_PRINTLN("");
	D_PRINTLN("loading song!!!!!!!!!!!!!!");

	char const* tagName;

	for (int32_t s = 0; s < kMaxNumSections; s++) {
		sections[s].num_repetitions = 0;
	}
	// Songs saved before section colours were stored use each section's default colour
	resetSectionColours(*this);
	for (int32_t y = 0; y < 8; y++) {
		sessionMacros[y].kind = NO_MACRO;
	}

	uint64_t newTimePerTimerTick = (uint64_t)1 << 32; // TODO: make better!

	// reverb mode is freeverb for songs that predate having multiple options. New songs will set it to mutable anyway
	// so this is only used as a fallback
	model = deluge::dsp::Reverb::Model::FREEVERB;

	if (!reader.match('{'))
		return Error::FILE_CORRUPTED;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		// D_PRINTLN(tagName); delayMS(30);
		switch (firstFourChars(tagName)) {

		// "reve" -> reverb
		case 0x65766572:
			if (!strcmp(tagName, "reverb")) {
				reader.match('{');
				while (*(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "model")) {
						model = static_cast<deluge::dsp::Reverb::Model>(reader.readTagOrAttributeValueInt());
						reader.exitTag("model");
					}
					else if (!strcmp(tagName, "roomSize")) {
						reverbRoomSize = (float)reader.readTagOrAttributeValueInt() / 2147483648u;
						reader.exitTag("roomSize");
					}
					else if (!strcmp(tagName, "dampening")) {
						reverbDamp = (float)reader.readTagOrAttributeValueInt() / 2147483648u;
						reader.exitTag("dampening");
					}
					else if (!strcmp(tagName, "width")) {
						int32_t widthInt = reader.readTagOrAttributeValueInt();
						if (widthInt == -2147483648) {
							widthInt = 2147483647; // Was being saved incorrectly in V2.1.0-beta1 and alphas, so we fix
							                       // it on read here!
						}
						reverbWidth = (float)widthInt / 2147483648u;
						reader.exitTag("width");
					}
					else if (!strcmp(tagName, "hpf")) {
						reverbHPF = (float)reader.readTagOrAttributeValueInt() / 2147483648u;
						reader.exitTag("hpf");
					}
					else if (!strcmp(tagName, "lpf")) {
						reverbLPF = (float)reader.readTagOrAttributeValueInt() / 2147483648u;
						reader.exitTag("lpf");
					}
					else if (!strcmp(tagName, "pan")) {
						reverbPan = reader.readTagOrAttributeValueInt();
						reader.exitTag("pan");
					}
					else if (!strcmp(tagName, "usbRouting")) {
						int32_t routing = reader.readTagOrAttributeValueInt();
						reverbSendUSBRouting = (routing > 0 && routing < deluge::usb_audio::kNumRoutings) ? routing : 0;
						reader.exitTag("usbRouting");
					}
					else if (!strcmp(tagName, "compressor")) {
						reader.match('{');
						while (*(tagName = reader.readNextTagOrAttributeName())) {
							if (!strcmp(tagName, "attack")) {
								reverbSidechainAttack = reader.readTagOrAttributeValueInt();
								reader.exitTag("attack");
							}
							else if (!strcmp(tagName, "release")) {
								reverbSidechainRelease = reader.readTagOrAttributeValueInt();
								reader.exitTag("release");
							}
							else if (!strcmp(tagName, "volume")) {
								reverbSidechainVolume = reader.readTagOrAttributeValueInt();
								reader.exitTag("volume");
							}
							else if (!strcmp(tagName, "shape")) {
								reverbSidechainShape = reader.readTagOrAttributeValueInt();
								reader.exitTag("shape");
							}
							else if (!strcmp(tagName, "syncLevel")) {
								reverbSidechainSync = (SyncLevel)convertSyncLevelFromFileValueToInternalValue(
								    reader.readTagOrAttributeValueInt());
								reverbSidechainSync = (SyncLevel)std::min((uint8_t)reverbSidechainSync, (uint8_t)9);
								reader.exitTag("syncLevel");
							}
							else {
								reader.exitTag(tagName);
							}
						}
						reader.exitTag("compressor", true);
					}
					else {
						reader.exitTag(tagName);
					}
				}
			}
			else {
				goto unknownTag;
			}
			reader.exitTag(nullptr, true); // exit value object
			break;

		case charsToIntegerConstant('x', 'S', 'c', 'r'):

			switch (firstFourChars(tagName + 4)) {

			// "oll\x00" ->xScroll
			case 0x006c6c6f:
				xScroll[NAVIGATION_CLIP] = reader.readTagOrAttributeValueInt();
				xScroll[NAVIGATION_CLIP] = std::max((int32_t)0, xScroll[NAVIGATION_CLIP]);
				break;

			// "ollS" -> xScrollSongView
			case 0x536c6c6f:
				if (!strcmp(tagName, "xScrollSongView")) {
					xScrollForReturnToSongView = reader.readTagOrAttributeValueInt();
					xScrollForReturnToSongView = std::max((int32_t)0, xScrollForReturnToSongView);
					break;
				}
				else {
					goto unknownTag;
				}

			// "ollA" -> xScrollArrangementView"
			case 0x416c6c6f:
				if (!strcmp(tagName, "xScrollArrangementView")) {
					xScroll[NAVIGATION_ARRANGEMENT] = reader.readTagOrAttributeValueInt();
					break;
				}
				else {
					goto unknownTag;
				}

			default:
				goto unknownTag;
			}

			reader.exitTag();
			break;

		// "xZoo..."
		case 0x6f6f5a78:

			// "xZoomSongView"
			if (!strcmp(tagName, "xZoomSongView")) {
				xZoomForReturnToSongView = reader.readTagOrAttributeValueInt();
				xZoomForReturnToSongView = std::max((int32_t)1, xZoomForReturnToSongView);
			}

			// "xZoom"
			else if (!strcmp(tagName, "xZoom")) {
				xZoom[NAVIGATION_CLIP] = reader.readTagOrAttributeValueInt();
				xZoom[NAVIGATION_CLIP] = std::max((uint32_t)1, xZoom[NAVIGATION_CLIP]);
			}
			else {
				goto unknownTag;
			}

			reader.exitTag();
			break;

		// "yScr..."
		case 0x72635379:

			switch (firstFourChars(tagName + 4)) {

			// "ollS" -> yScrollSongView"
			case 0x536c6c6f:
				if (!strcmp(tagName, "yScrollSongView")) {
					songViewYScroll = reader.readTagOrAttributeValueInt();
					songViewYScroll = std::max(1 - kDisplayHeight, songViewYScroll);
					break;
				}
				else {
					goto unknownTag;
				}

			// "yScrollArrangementView"
			case 0x416c6c6f:
				if (!strcmp(tagName, "yScrollArrangementView")) {
					arrangementYScroll = reader.readTagOrAttributeValueInt();
					arrangementYScroll = std::max(1 - kDisplayHeight, arrangementYScroll);
					break;
				}
				else {
					goto unknownTag;
				}

			default:
				goto unknownTag;
			}
			reader.exitTag();
			break;

		default:
unknownTag:
			if (!strcmp(tagName, "firmwareVersion") || !strcmp(tagName, "earliestCompatibleFirmware")) {
				reader.tryReadingFirmwareTagFromFile(tagName, false);
				reader.exitTag(tagName);
			}
			else if (!strcmp(tagName, "preview") || !strcmp(tagName, "previewNumPads")) {
				reader.tryReadingFirmwareTagFromFile(tagName, false);
				reader.exitTag(tagName);
			}
			else if (!strcmp(tagName, "sessionLayout")) {
				sessionLayout = (SessionLayoutType)reader.readTagOrAttributeValueInt();
				reader.exitTag("sessionLayout");
			}
			else if (!strcmp(tagName, "loopSong")) {
				loopSong = reader.readTagOrAttributeValueInt() != 0;
				reader.exitTag("loopSong");
			}
			else if (!strcmp(tagName, "arrangerLoopStart")) {
				arrangerLoop.start = std::clamp(reader.readTagOrAttributeValueInt(), 0_i32, kMaxSequenceLength);
				reader.exitTag("arrangerLoopStart");
			}
			else if (!strcmp(tagName, "arrangerLoopEnd")) {
				arrangerLoop.end = std::clamp(reader.readTagOrAttributeValueInt(), 0_i32, kMaxSequenceLength);
				reader.exitTag("arrangerLoopEnd");
			}
			else if (!strcmp(tagName, "arrangerLoopOn")) {
				arrangerLoop.on = reader.readTagOrAttributeValueInt() != 0;
				reader.exitTag("arrangerLoopOn");
			}

			else if (!strcmp(tagName, "songGridScrollX")) {
				songGridScrollX = reader.readTagOrAttributeValueInt();
				reader.exitTag("songGridScrollX");
			}

			else if (!strcmp(tagName, "songGridScrollY")) {
				songGridScrollY = reader.readTagOrAttributeValueInt();
				reader.exitTag("songGridScrollY");
			}

			else if (!strcmp(tagName, "xZoomArrangementView")) {
				xZoom[NAVIGATION_ARRANGEMENT] = reader.readTagOrAttributeValueInt();
				reader.exitTag("xZoomArrangementView");
			}

			else if (!strcmp(tagName,
			                 "inArrangementView")) { // For V2.0 pre-beta songs. There'd be another way to detect
				                                     // this...
				lastClipInstanceEnteredStartPos = 0;
				reader.exitTag("inArrangementView");
			}

			else if (!strcmp(tagName, "currentTrackInstanceArrangementPos")) {
				lastClipInstanceEnteredStartPos = reader.readTagOrAttributeValueInt();
				reader.exitTag("currentTrackInstanceArrangementPos");
			}

			else if (!strcmp(tagName, "arrangementAutoScrollOn")) {
				arrangerAutoScrollModeActive = reader.readTagOrAttributeValueInt();
				reader.exitTag("arrangementAutoScrollOn");
			}

			else if (!strcmp(tagName, "timePerTimerTick")) {
				newTimePerTimerTick = (newTimePerTimerTick & (uint64_t)0xFFFFFFFF)
				                      | ((uint64_t)reader.readTagOrAttributeValueInt() << 32);
				reader.exitTag("timePerTimerTick");
			}

			else if (!strcmp(tagName, "timerTickFraction")) {
				newTimePerTimerTick = (newTimePerTimerTick & ((uint64_t)0xFFFFFFFF << 32))
				                      | (uint64_t)(uint32_t)reader.readTagOrAttributeValueInt();
				reader.exitTag("timerTickFraction");
			}

			else if (!strcmp(tagName, "inputTickMagnitude")) {
				insideWorldTickMagnitude = reader.readTagOrAttributeValueInt();
				reader.exitTag("inputTickMagnitude");
			}

			else if (!strcmp(tagName, "rootNote")) {
				key.rootNote = reader.readTagOrAttributeValueInt();
				reader.exitTag("rootNote");
			}

			else if (!strcmp(tagName, "swingAmount")) {
				swingAmount = reader.readTagOrAttributeValueInt();
				swingAmount = std::min(swingAmount, (int8_t)49);
				swingAmount = std::max(swingAmount, (int8_t)-49);
				reader.exitTag("swingAmount");
			}

			else if (!strcmp(tagName, "swingInterval")) {
				// swingInterval, unlike other "sync" type params, we're going to read as just its plain old int32_t
				// value, and only shift it by insideWorldTickMagnitude after reading the whole song. This is
				// because these two attributes could easily be stored in either order in the file, so we won't know
				// both until the end. Also, in firmware pre V3.1.0-alpha, all "sync" values were stored as plain
				// old ints, to be read irrespective of insideWorldTickMagnitude
				swingInterval = reader.readTagOrAttributeValueInt();
				reader.exitTag("swingInterval");
			}

			else if (!strcmp(tagName, "timeSignature")) {
				// An invalid one is ignored: the song is 4/4.
				timeSignature = TimeSignature::parse(reader.readTagOrAttributeValue()).value_or(TimeSignature{});
				reader.exitTag("timeSignature");
			}

			else if (!strcmp(tagName, "tripletsLevel")) {
				tripletsLevel = reader.readTagOrAttributeValueInt();
				reader.exitTag("tripletsLevel");
				tripletsOn = true;
			}

			else if (!strcmp(tagName, "activeModFunction")) {
				globalEffectable.modKnobMode = reader.readTagOrAttributeValueInt();
				globalEffectable.modKnobMode = std::min(globalEffectable.modKnobMode, (uint8_t)(kNumModButtons - 1));
				reader.exitTag("activeModFunction");
			}

			else if (!strcmp(tagName, "affectEntire")) {
				affectEntire = reader.readTagOrAttributeValueInt();
				reader.exitTag("affectEntire");
			}

			else if (!strcmp(tagName, "lastSelectedParamID")) {
				lastSelectedParamID = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamID");
			}

			else if (!strcmp(tagName, "lastSelectedParamKind")) {
				lastSelectedParamKind = static_cast<params::Kind>(reader.readTagOrAttributeValueInt());
				reader.exitTag("lastSelectedParamKind");
			}

			else if (!strcmp(tagName, "lastSelectedParamShortcutX")) {
				lastSelectedParamShortcutX = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamShortcutX");
			}

			else if (!strcmp(tagName, "lastSelectedParamShortcutY")) {
				lastSelectedParamShortcutY = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamShortcutY");
			}

			else if (!strcmp(tagName, "lastSelectedParamArrayPosition")) {
				lastSelectedParamArrayPosition = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamArrayPosition");
			}

			// legacy section, read as part of global effectable (songParams tag) post c1.1
			else if (!strcmp(tagName, "songCompressor")) {
				while (*(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "attack")) {
						q31_t masterCompressorAttack = reader.readTagOrAttributeValueInt();
						globalEffectable.compressor.setAttack(masterCompressorAttack);
						reader.exitTag("attack");
					}
					else if (!strcmp(tagName, "release")) {
						q31_t masterCompressorRelease = reader.readTagOrAttributeValueInt();
						globalEffectable.compressor.setRelease(masterCompressorRelease);
						reader.exitTag("release");
					}
					else if (!strcmp(tagName, "thresh")) {
						q31_t masterCompressorThresh = reader.readTagOrAttributeValueInt();
						globalEffectable.compressor.setThreshold(masterCompressorThresh);
						reader.exitTag("thresh");
					}
					else if (!strcmp(tagName, "ratio")) {
						q31_t masterCompressorRatio = reader.readTagOrAttributeValueInt();
						globalEffectable.compressor.setRatio(masterCompressorRatio);
						reader.exitTag("ratio");
					}
					else if (!strcmp(tagName, "compHPF")) {
						q31_t masterCompressorSidechain = reader.readTagOrAttributeValueInt();
						globalEffectable.compressor.setSidechain(masterCompressorSidechain);
						reader.exitTag("compHPF");
					}
					else {
						reader.exitTag(tagName);
					}
				}
				reader.exitTag("songCompressor");
			}

			else if (!strcmp(tagName, "modeNotes")) {
				key.modeNotes.clear();
				reader.match('[');
				// Read in all the modeNotes
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "modeNote")) {
						key.modeNotes.addUntrusted(reader.readTagOrAttributeValueInt());
						reader.exitTag("modeNote", true);
					}
					else {
						reader.exitTag(tagName);
					}
				}
				reader.exitTag("modeNotes");
				reader.match(']');
			}

			else if (!strcmp(tagName, "chordMem")) {
				reader.match('[');
				int slot_index = 0;
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "chord")) {
						int y = slot_index++;
						if (y >= kDisplayHeight) {
							reader.exitTag("chord");
							continue;
						}
						int i = 0;
						reader.match('[');
						while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
							if (!strcmp(tagName, "note")) {
								reader.match('{');
								while (*(tagName = reader.readNextTagOrAttributeName())) {
									if (!strcmp(tagName, "code")) {
										if (i < MAX_NOTES_CHORD_MEM) {
											chordMem[y][i] = reader.readTagOrAttributeValueInt();
										}
									}
									else {
										reader.exitTag();
									}
								}
								i++;
								reader.match('}'); // note value object
								reader.match('}'); // note box
							}
							else {
								reader.exitTag();
							}
						}
						chordMemNoteCount[y] = std::min(MAX_NOTES_CHORD_MEM, i);
						reader.match(']'); // close note array.
						reader.match('}'); // close chord box.
					}
					else {
						reader.exitTag();
					}
				}
				reader.match(']');
				reader.exitTag("chordMem");
			}

			else if (!strcmp(tagName, "sessionMacros")) {
				int slot_index = 0;
				reader.match('[');
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "macro")) {
						int y = slot_index++;
						if (y >= 8) {
							reader.exitTag("macro", true);
							continue;
						}
						auto& m = sessionMacros[y];
						reader.match('{'); // enter value object
						while (*(tagName = reader.readNextTagOrAttributeName())) {
							if (!strcmp(tagName, "kind")) {
								const char* kind = reader.readTagOrAttributeValue();
								if (!strcmp(kind, "clip_launch")) {
									m.kind = CLIP_LAUNCH;
								}
								else if (!strcmp(kind, "output_cycle")) {
									m.kind = OUTPUT_CYCLE;
								}
								else if (!strcmp(kind, "section")) {
									m.kind = SECTION;
								}
							}
							else if (!strcmp(tagName, "clip")) {
								int32_t index = reader.readTagOrAttributeValueInt();
								if (index >= 0 && index < sessionClips.getNumElements()) {
									m.clip = sessionClips.getClipAtIndex(index);
								}
							}
							else if (!strcmp(tagName, "output")) {
								int32_t index = reader.readTagOrAttributeValueInt();
								Output* thisOutput;
								for (thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
									if (index == 0) {
										break;
									}
									index--;
								}
								m.output = thisOutput;
							}
							else if (!strcmp(tagName, "section")) {
								m.section = reader.readTagOrAttributeValueInt();
							}
						}

						if ((m.kind == CLIP_LAUNCH && m.clip == nullptr)
						    || (m.kind == OUTPUT_CYCLE && m.output == nullptr)) {
							m.kind = NO_MACRO;
						}
					}
					else {
						reader.exitTag();
					}
					reader.match('}'); // end value object
					reader.match('}'); // end box
				}
				reader.match(']'); // end array
				reader.exitTag("sessionMacros");
			}

			else if (!strcmp(tagName, "scales")) {
				reader.match('{');
				while (*(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "userScale")) {
						userScaleNotes = NoteSet(reader.readTagOrAttributeValueInt());
					}
					else if (!strcmp(tagName, "disabledPresetScales")) {
						disabledPresetScales = std::bitset<NUM_PRESET_SCALES>(reader.readTagOrAttributeValueInt());
					}
					reader.exitTag(tagName);
				}
				reader.exitTag("scales", true);
			}

			else if (!strcmp(tagName, "sections")) {
				// Read in all the sections
				reader.match('[');
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "section")) {

						uint8_t id = 255;
						MIDICable* cable = nullptr;
						uint8_t channel = 255;
						uint8_t note = 255;
						int16_t numRepeats = 0;
						// Missing colour attributes in older songs leave the default mapping intact.
						int32_t colour_index = -1;
						// Missing or invalid in a song: the section follows the song's.
						std::optional<TimeSignature> timeSignature;
						reader.match('{');
						while (*(tagName = reader.readNextTagOrAttributeName())) {
							if (!strcmp(tagName, "id")) {
								id = reader.readTagOrAttributeValueInt();
							}

							else if (!strcmp(tagName, "numRepeats")) {
								numRepeats = reader.readTagOrAttributeValueInt();
								if (numRepeats < -2 || numRepeats > 9999) {
									numRepeats = 0;
								}
							}

							else if (strcmp(tagName, "colour") == 0) {
								colour_index = reader.readTagOrAttributeValueInt();
							}

							else if (strcmp(tagName, "timeSignature") == 0) {
								timeSignature = TimeSignature::parse(reader.readTagOrAttributeValue());
							}

							// Annoyingly, I used one-off tag names here, rather than it conforming to what the
							// LearnedMIDI class now uses.
							else if (!strcmp(tagName, "midiCommandDevice")) {
								cable = MIDIDeviceManager::readDeviceReferenceFromFile(reader);
							}

							else if (!strcmp(tagName, "midiCommandChannel")) {
								channel = reader.readTagOrAttributeValueInt();
							}

							else if (!strcmp(tagName, "midiCommandNote")) {
								note = reader.readTagOrAttributeValueInt();
							}

							reader.exitTag(tagName); // exit undefined tag.
						}

						if (id < kMaxNumSections) {
							// channel may be a plain channel (0-15), an MPE zone (16-17), or CC-encoded
							// (channel + IS_A_CC) — see LearnedMIDI::channelOrZone.
							if (channel < IS_A_PC && note < 128) {
								sections[id].launchMIDICommand.cable = cable;
								sections[id].launchMIDICommand.channelOrZone = channel;
								sections[id].launchMIDICommand.noteOrCC = note;
							}
							sections[id].num_repetitions = numRepeats;
							// Only replace the default with a valid palette index from the song file.
							if (colour_index >= 0 && colour_index < kMaxNumSections) {
								sections[id].colour_index = static_cast<uint8_t>(colour_index);
							}
							sections[id].timeSignature = timeSignature;
						}
						reader.match('}');               // leave values object
						reader.exitTag("section", true); // leave box.
					}
					else {
						reader.exitTag(tagName);
					}
				}
				reader.exitTag("sections");
				reader.match(']');
			}

			else if (!strcmp(tagName, "instruments")) {
				reader.match('[');
				Output** lastPointer = &firstOutput;
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {

					void* memory;
					Output* newOutput;
					char const* defaultDirPath;
					Error error;

					if (!strcmp(tagName, "audioTrack")) {
						memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(AudioOutput));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						newOutput = new (memory) AudioOutput();
						reader.match('{');
						goto loadOutput;
					}

					else if (!strcmp(tagName, "sound")) {
						memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(SoundInstrument));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						reader.match('{');
						newOutput = new (memory) SoundInstrument();
						defaultDirPath = "SYNTHS";

setDirPathFirst:
						error = ((Instrument*)newOutput)->dirPath.set(defaultDirPath);
						if (error != Error::NONE) {
gotError:
							newOutput->~Output();
							delugeDealloc(memory);
							return error;
						}

loadOutput:
						error = newOutput->readFromFile(
						    reader, this, nullptr,
						    0); // If it finds any default params, it'll make a ParamManager and "back it up"

						if (error != Error::NONE) {
							goto gotError;
						}
						if (newOutput->type != OutputType::AUDIO) {
							static_cast<Instrument*>(newOutput)->mightExistOnCard = true;
						}
						*lastPointer = newOutput;
						lastPointer = &newOutput->next;
						reader.match('}');
					}

					else if (!strcmp(tagName, "kit")) {
						memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Kit));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						reader.match('{');
						newOutput = new (memory) Kit();
						defaultDirPath = "KITS";
						goto setDirPathFirst;
					}
					// old firmwares used midiChannel or mpeZone depending on the type, but this distinction is never
					// used. The distinction is later in a different tag which can be "midiChannel" or "zone"
					else if (!strcmp(tagName, "midi") || !strcmp(tagName, "midiChannel")
					         || !strcmp(tagName, "mpeZone")) {
						memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(MIDIInstrument));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						newOutput = new (memory) MIDIInstrument();
						goto loadOutput;
					}

					else if (!strcmp(tagName, "cvChannel")) {
						memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(CVInstrument));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						newOutput = new (memory) CVInstrument();
						goto loadOutput;
					}

					reader.exitTag(tagName, true);
				}
				reader.exitTag("instruments");
				reader.match(']');
			}

			else if (!strcmp(tagName, "songParams")) {
				reader.match('{');
				GlobalEffectableForClip::readParamsFromFile(reader, &paramManager, 2147483647);
				reader.exitTag("songParams", true);
			}

			else if (!strcmp(tagName, "tracks") || !strcmp(tagName, "sessionClips")) {
				Error error = readClipsFromFile(reader, &sessionClips);
				if (error != Error::NONE) {
					return error;
				}
				reader.exitTag();
			}

			else if (!strcmp(tagName, "arrangementOnlyTracks") || !strcmp(tagName, "arrangementOnlyClips")) {
				Error error = readClipsFromFile(reader, &arrangementOnlyClips);
				if (error != Error::NONE) {
					return error;
				}
				reader.exitTag();
			}

			else if ((strcmp(tagName, "presetPatchedParams") == 0) || (strcmp(tagName, "presetUnpatchedParams") == 0)
			         || (strcmp(tagName, "presetPatchCables") == 0)) {
				// Song baselines always come from this load, never historical metadata.
				reader.exitTag(tagName);
			}
			else {
				Error result =
				    globalEffectable.readTagFromFile(reader, tagName, &paramManager, 2147483647, nullptr, this);
				if (result == Error::NONE) {}
				else if (result != Error::RESULT_TAG_UNUSED) {
					return result;
				}
				else {
					Error result = reader.tryReadingFirmwareTagFromFile(tagName, false);
					if (result != Error::NONE && result != Error::RESULT_TAG_UNUSED) {
						return result;
					}
					if (ALPHA_OR_BETA_VERSION) {
						D_PRINTLN("unknown tag:  %s", tagName);
					}
					reader.exitTag(tagName);
				}
			}
		}
	}

	if (song_firmware_version >= FirmwareVersion::official({3, 1, 0, "alpha2"})) {
		// Basically, like all other "sync" type parameters, the file value and internal value are different for
		// swingInterval. But unlike other ones, which get converted as we go, we do this one at the end once we
		// know we have enough info to do the conversion
		swingInterval = convertSyncLevelFromFileValueToInternalValue(swingInterval);
	}
	swingInterval = std::min(swingInterval, (uint8_t)9);

	// A song loads into session playback, which plays the song's own values, so reading leaves no automation offset.
	// Arrangement playback sets the offsets from the curves. The tempo then follows the clock the file saved.
	UnpatchedParamSet* song_params = paramManager.getUnpatchedParamSet();
	for (int32_t p = 0; p < song_params->getNumParams(); ++p) {
		song_params->params[p].clearAutomationOffset();
	}
	setTimePerTimerTick(newTimePerTimerTick);

	// make sure the bpm param matches the ticks in case something went wrong? ref issue 2455, possible cause is invalid
	// tempo param
	setBPM(calculateBPM(), false);

	// Ensure all arranger-only Clips have their section as 255
	for (int32_t t = 0; t < arrangementOnlyClips.getNumElements(); t++) {
		Clip* clip = arrangementOnlyClips.getClipAtIndex(t);

		clip->section = 255;
		clip->gotInstanceYet = false;
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	int32_t count = 0;

	// Match all Clips up with their Output
	// For each Clip in session and arranger
	std::array<ClipArray*, 2> const arrays{
	    &sessionClips,
	    &arrangementOnlyClips,
	};
	for (ClipArray* clipArray : arrays) {
		for (int32_t c = 0; c < clipArray->getNumElements(); c++) {
			Clip* thisClip = clipArray->getClipAtIndex(c); // TODO: deal with other Clips too!

			if (!(count & 31)) {
				AudioEngine::routineWithClusterLoading();
				AudioEngine::logAction("aaa0");
			}
			count++;

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(thisClip);

			// An old song's unsynced arpeggiator rates were converted as they were read: a clip's own in
			// InstrumentClip::readFromFile(), a synth's in Sound::readFromFile().
			Error error = thisClip->claimOutput(modelStackWithTimelineCounter);
			if (error != Error::NONE) {
				return error;
			}
		}
	}

	AudioEngine::logAction("matched up");

	AudioEngine::routineWithClusterLoading();

	anyOutputsSoloingInArrangement = false;

	D_PRINTLN("aaa1");

	// Match all ClipInstances up with their Clip. And while we're at it, check if any Outputs are soloing in
	// arranger
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->soloingInArrangementMode) {
			anyOutputsSoloingInArrangement = true;
		}

		if (thisOutput->type == OutputType::AUDIO && thisOutput->clipInstances.getNumElements() == 0) {
			// Backups are keyed by the ModControllableAudio subobject, which isn't at the start of an AudioOutput
			auto* modControllable = static_cast<ModControllableAudio*>(thisOutput->toModControllable());
			if (getBackedUpParamManagerPreferablyWithClip(modControllable, nullptr) == nullptr) {
				// This clip has no way to get a param manager, and no clips to help it out. Need to create a backup or
				// things will go wrong later.
				ParamManagerForTimeline paramManager{};

				paramManager.setupUnpatched();
				GlobalEffectable::initParams(&paramManager);

				this->backUpParamManager(modControllable, nullptr, &paramManager);
			}
		}

		for (int32_t i = 0; i < thisOutput->clipInstances.getNumElements(); i++) {
			ClipInstance* thisInstance = thisOutput->clipInstances.getElement(i);

			// Grab out the encoded Clip reference and turn it into an actual Clip*
			uint32_t clipCode = (uint32_t)thisInstance->clip;

			// Special case for NULL Clip
			if (clipCode == 0xFFFFFFFF) {
				thisInstance->clip = nullptr;
			}

			else {
				uint32_t lookingForIndex = clipCode & ~((uint32_t)1 << 31);
				bool isArrangementClip = clipCode >> 31;

				ClipArray* clips = isArrangementClip ? &arrangementOnlyClips : &sessionClips;

				if (lookingForIndex >= clips->getNumElements()) {
#if ALPHA_OR_BETA_VERSION
					display->displayPopup("E248");
#endif
skipInstance:
					thisOutput->clipInstances.deleteAtIndex(i);
					i--;
					continue;
				}

				thisInstance->clip = clips->getClipAtIndex(lookingForIndex);

				// If Instrument mismatch somehow...
				if (thisInstance->clip->output != thisOutput) {
#if ALPHA_OR_BETA_VERSION
					display->displayPopup("E451"); // Changed from E041 - was a duplicate.
#endif
					goto skipInstance;
				}

				// If arrangement-only and it somehow had already got a ClipInstance...
				if (isArrangementClip && thisInstance->clip->gotInstanceYet) {

#if ALPHA_OR_BETA_VERSION
					display->displayPopup("E042");
#endif
					goto skipInstance;
				}

				// If still here, can mark the Clip as claimed
				thisInstance->clip->gotInstanceYet = true;
			}
		}
		if (thisOutput->type == OutputType::AUDIO) {
			auto ao = (AudioOutput*)thisOutput;
			if (ao->inputChannel == AudioInputChannel::SPECIFIC_OUTPUT) {
				// getOutputFromIndex() falls back to the first output, so don't let a missing or bad index land there
				int32_t index = ao->outputRecordingFromIndex;
				ao->setOutputRecordingFrom((index >= 0 && index < getNumOutputs()) ? getOutputFromIndex(index)
				                                                                   : nullptr);
			}
		}
		// If saved before V2.1, set sample-based synth instruments to linear interpolation, cos that's how it was
		if (song_firmware_version < FirmwareVersion::official({2, 1, 0, "beta"})) {
			if (thisOutput->type == OutputType::SYNTH) {
				SoundInstrument* sound = (SoundInstrument*)thisOutput;

				for (int32_t s = 0; s < kNumSources; s++) {
					Source* source = &sound->sources[s];
					if (source->oscType == OscType::SAMPLE) {
						source->sampleControls.interpolationMode = InterpolationMode::LINEAR;
					}
				}
			}
		}
	}

	outputClipInstanceListIsCurrentlyInvalid = false; // All clipInstances are valid now.

	D_PRINTLN("aaa2");

	// Ensure no arrangement-only Clips with no ClipInstance
	// For each Clip in arrangement
	for (int32_t c = 0; c < arrangementOnlyClips.getNumElements(); c++) {
		Clip* clip = arrangementOnlyClips.getClipAtIndex(c);

		if (!clip->gotInstanceYet) {
#if ALPHA_OR_BETA_VERSION
			display->displayPopup("E043");
#endif
			if (currentClip == clip) {
				currentClip = nullptr;
			}
			if (syncScalingClip == clip) {
				syncScalingClip = nullptr;
			}

			arrangementOnlyClips.deleteAtIndex(c);
			deleteClipObject(clip, false, InstrumentRemoval::NONE);
			c--;
		}
	}

	// Pre V1.2...
	if (song_firmware_version < FirmwareVersion::official({1, 2, 0})) {

		deleteAllBackedUpParamManagers(true); // Before V1.2, lots of extras of these could be created during loading
		globalEffectable.compensateVolumeForResonance(&paramManager);
	}

	if (syncScalingClip) {
		Clip* newInputTickScaleClip = syncScalingClip;
		syncScalingClip = nullptr; // We shouldn't have set this manually earlier, anyway - we just saved hassle
		setInputTickScaleClip(newInputTickScaleClip);
	}

	D_PRINTLN("aaa3");
	AudioEngine::logAction("aaa3.1");

	AudioEngine::routineWithClusterLoading();

	reassessWhetherAnyClipsSoloing();

	AudioEngine::logAction("aaa4.2");

	resolveLoadedDistortionModes();
	convertLegacyParams();
	setupPatchingForAllParamManagers();
	AudioEngine::logAction("aaa4.3");

	AudioEngine::routineWithClusterLoading();

	int32_t playbackWillStartInArrangerAtPos = playbackHandler.playbackState ? lastClipInstanceEnteredStartPos : -1;

	AudioEngine::logAction("aaa5.1");
	sortOutWhichClipsAreActiveWithoutSendingPGMs(modelStack, playbackWillStartInArrangerAtPos);
	AudioEngine::logAction("aaa5.2");

	// Loading adds note rows one at a time, so each clip's row array ends up with spare rows that can push it into
	// the next allocator size class (8 kit rows in a 4 KB block). Give the spare back now all the rows are in.
	for (Clip* clip : AllClips::everywhere(this)) {
		if (clip->type == ClipType::INSTRUMENT) {
			static_cast<InstrumentClip*>(clip)->noteRows.shrinkAllocationToFit();
		}
	}

	AudioEngine::routineWithClusterLoading();

	// Capture after file migration and tempo reconciliation. Relative automation
	// remains bound to the song scalar; loading establishes a fresh zero offset. Without memory to hold the
	// baselines, fail the load: capturing them later would take whatever the song's values were then.
	if (!globalEffectable.bindPresetValues(&paramManager)) {
		return Error::INSUFFICIENT_RAM;
	}
	return Error::NONE;
}

Error Song::readClipsFromFile(Deserializer& reader, ClipArray* clipArray) {
	char const* tagName;
	reader.match('[');
	while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {

		int32_t allocationSize;
		ClipType clipType;

		if (!strcmp(tagName, "track") || !strcmp(tagName, "instrumentClip")) {
			allocationSize = sizeof(InstrumentClip);
			clipType = ClipType::INSTRUMENT;

readClip:
			if (!clipArray->ensureEnoughSpaceAllocated(1)) {
				return Error::INSUFFICIENT_RAM;
			}

			void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(allocationSize);
			if (!memory) {
				return Error::INSUFFICIENT_RAM;
			}

			Clip* newClip;
			if (clipType == ClipType::INSTRUMENT) {
				newClip = new (memory) InstrumentClip();
			}
			else {
				newClip = new (memory) AudioClip();
			}

			Error error = newClip->readFromFile(reader, this);
			if (error != Error::NONE) {
				newClip->~Clip();
				delugeDealloc(memory);
				return error;
			}

			clipArray->insertClipAtIndex(newClip, clipArray->getNumElements()); // We made sure enough space, above

			reader.exitTag(nullptr, true); // exit value object
			reader.match('}');             // exit box.
		}
		else if (!strcmp(tagName, "audioClip")) {
			allocationSize = sizeof(AudioClip);
			clipType = ClipType::AUDIO;

			goto readClip;
		}
		else if (*tagName) {
			reader.exitTag(tagName);
		}
	}
	reader.match(']'); // leave array.
	return Error::NONE;
}

// Needs to be in a separate function than the above because the main song XML file needs to be closed first before
// this is called, because this will open other (sample) files
void Song::loadAllSamples(bool mayActuallyReadFiles) {

	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->loadAllAudioFiles(mayActuallyReadFiles);
	}

	// NOTE: Using AllClips instead of AudioClips to ensure we call into the audio engine during
	// the scan, instead of only when we find audio clips!
	uint32_t c = 0;
	for (Clip* clip : AllClips::everywhere(this)) {
		// If not reading files, high chance that we'll be searching through memory a lot and not reading the card
		// (which would call the audio routine), so we'd better call the audio routine here.
		if (!mayActuallyReadFiles && !(c++ & 7)) { // 31 bad. 15 seems to pass. 7 to be safe
			AudioEngine::logAction("Song::loadAllSamples");
			AudioEngine::routineWithClusterLoading();
		}
		if (clip->type == ClipType::AUDIO) {
			((AudioClip*)clip)->loadSample(mayActuallyReadFiles);
		}
	}
}

void Song::loadCrucialSamplesOnly() {
	// TODO: This searches just as much as loadAllSamples, why does this not need to call into the
	// audio engine? Is the searching actually ok, and only the loadSample() counts should be considered
	// for calling into the audio engine?
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->getActiveClip() && isClipActive(thisOutput->getActiveClip())) {
			thisOutput->loadCrucialAudioFilesOnly();
		}
	}

	for (AudioClip* clip : AudioClips::everywhere(this)) {
		if (clip->isActiveOnOutput()) {
			clip->loadSample(true);
		}
	}
}

void Song::deleteSoundsWhichWontSound() {

	// Delete Clips inactive on Output
	// For each Clip in session and arranger
	AllClips allClips = AllClips::everywhere(this);
	for (ClipIterator it = allClips.begin(); it != allClips.end();) {
		Clip* clip = *it;

		AudioEngine::routineWithClusterLoading();
		if (!clip->isActiveOnOutput() && clip != view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
			// Arranger ClipInstances may still reference this Clip - remove them so they don't dangle (E455)
			clip->output->deleteAnyInstancesOfClip(clip);
			it.deleteClip(InstrumentRemoval::NONE);
		}
		else {
			++it;
		}
	}

	// Now there's only one Clip left per Output

	// Delete Clips which won't sound
	// For each Clip in session and arranger
	for (ClipIterator it = allClips.begin(); it != allClips.end();) {
		Clip* clip = *it;

		AudioEngine::routineWithClusterLoading();
		if (clip->deleteSoundsWhichWontSound(this)) {
			clip->output->deleteAnyInstancesOfClip(clip);
			it.deleteClip(InstrumentRemoval::DELETE);
		}
		else {
			++it;
		}
	}

	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->clipInstances.empty();
	}

	// As deleting any output does (deleteOutput()): a backup left, bound to an instrument's baselines, would read them
	// freed.
	for (Output* output = firstHibernatingInstrument; output != nullptr; output = output->next) {
		output->deleteBackedUpParamManagers(this);
		checkNothingBoundToBaselinesOf(output);
	}
	deleteAllOutputs((Output**)&firstHibernatingInstrument);
	deleteHibernatingMIDIInstrument();

	// Can't delete the ones with no Clips, cos these might be needed by their ModControllables
	deleteAllBackedUpParamManagersWithClips();
}

void Song::renderAudio(std::span<StereoSample> outputBuffer, int32_t* reverbBuffer, int32_t sideChainHitPending) {

	// int32_t volumePostFX = getParamNeutralValue(params::GLOBAL_VOLUME_POST_FX);
	int32_t volumePostFX =
	    getFinalParameterValueVolume(
	        134217728, cableToLinearParamShortcut(paramManager.getUnpatchedValueForRender(params::UNPATCHED_VOLUME)))
	    >> kSongVolumeAdjustmentShift;

	// A "post-FX volume" calculation also happens in audioDriver.render(), which is a bit more relevant really
	// because that's where filters are happening

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	AudioEngine::logAction("Start output render");
	for (Output *output = firstOutput, *next; output; output = next) {
		// Read alongside inValidState (same cache line): rendering this Output often evicts it
		next = output->next;
		if (!output->inValidState) {
			continue;
		}

		bool isClipActiveNow =
		    (output->getActiveClip() && isClipActive(output->getActiveClip()->getClipBeingRecordedFrom()));
		if (output->shouldRenderInSong()) {
			// A track routed to multitrack USB renders into its bus instead of the main mix - or, for a single
			// channel, into a buffer that's then folded to mono into it. Never while multitrack's off
			std::span<StereoSample> destination = outputBuffer;
			uint8_t usbRouting = 0;
			if (deluge::usb_audio::routingToTrackBuses) [[unlikely]] {
				usbRouting = output->getUSBBus();
				if (usbRouting) {
					destination = deluge::usb_audio::trackDestination(usbRouting, outputBuffer.size());
				}
			}
			// Holds off every interrupt except USB audio's, which can't wait for a render
			InterruptMaskGuard guard{RENDER_INTERRUPT_MASK};
			output->renderOutput(modelStack, destination, reverbBuffer, volumePostFX >> 1, sideChainHitPending,
			                     !isClipActiveNow, isClipActiveNow);
			if (deluge::usb_audio::isMonoRouting(usbRouting)) [[unlikely]] {
				deluge::usb_audio::mixToMonoChannel(usbRouting, destination);
			}
		}
#if DO_AUDIO_LOG
		char buf[64];
		snprintf(buf, sizeof(buf), "complete: %s", output->name.get());
		AudioEngine::logAction(buf);
#endif
	}
	AudioEngine::logAction("done rendering outputs");
	// If recording the "MIX", this is the place where we want to grab it - before any master FX or volume applied
	// Go through each SampleRecorder, feeding them audio
	for (SampleRecorder* recorder = AudioEngine::firstRecorder; recorder; recorder = recorder->next) {

		if (recorder->status >= RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING) {
			continue;
		}

		if (recorder->mode == AudioInputChannel::MIX) {
			recorder->feedAudio(outputBuffer, true);
		}
	}
	AudioEngine::logAction("done recorders");

	Delay::State delayWorkingState = globalEffectable.createDelayWorkingState(paramManager);

	int32_t postReverbVolume = paramNeutralValues[params::GLOBAL_VOLUME_POST_REVERB_SEND];
	int32_t reverb_send_amount = getFinalParameterValueVolume(
	    paramNeutralValues[params::GLOBAL_REVERB_AMOUNT],
	    cableToLinearParamShortcut(paramManager.getUnpatchedValueForRender(params::UNPATCHED_REVERB_SEND_AMOUNT)));

	// don't bother checking if sound is coming in - its just to save resources and if nothing is being rendered we
	// don't need to
	globalEffectable.processFXForGlobalEffectable(outputBuffer, &volumePostFX, &paramManager, delayWorkingState, true,
	                                              reverb_send_amount >> 3);

	globalEffectable.processReverbSendAndVolume(outputBuffer, reverbBuffer, volumePostFX, postReverbVolume,
	                                            reverb_send_amount >> 1);
	AudioEngine::logAction("done global effectables");

	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn
	    && currentPlaybackMode == &arrangement) {
		const bool result = params::kMaxNumUnpatchedParams > 32
		                        ? paramManager.getUnpatchedParamSetSummary()->whichParamsAreInterpolating[0]
		                              || paramManager.getUnpatchedParamSetSummary()->whichParamsAreInterpolating[1]
		                        : paramManager.getUnpatchedParamSetSummary()->whichParamsAreInterpolating[0];
		if (result) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings = addToModelStack(modelStack);
			paramManager.tickSamples(outputBuffer.size(), modelStackWithThreeMainThings);
		}
	}
	AudioEngine::logAction("done render");
}

void Song::setTimePerTimerTick(uint64_t newTimeBig, bool shouldLogAction) {

	if (shouldLogAction) {
		actionLogger.recordTempoChange(timePerTimerTickBig, newTimeBig);
	}

	// Alter timing of next and last timer ticks
	if (currentSong == this && playbackHandler.isInternalClockActive()) {
		uint32_t timeSinceLastTimerTick =
		    AudioEngine::audioSampleTimer - (uint32_t)(playbackHandler.timeLastTimerTickBig >> 32);

		// Using intermediary float here is best: newTimeBig might be a huge number, and below about 2bpm (so not
		// that low), multiplying it by timeSinceLastTimerTick can overflow a uint64_t
		timeSinceLastTimerTick = (float)timeSinceLastTimerTick * newTimeBig / timePerTimerTickBig;

		playbackHandler.timeLastTimerTickBig =
		    (uint64_t)(uint32_t)(AudioEngine::audioSampleTimer - timeSinceLastTimerTick) << 32;

		uint32_t timeTilNextTimerTick =
		    (uint32_t)(playbackHandler.timeNextTimerTickBig >> 32) - AudioEngine::audioSampleTimer;

		// Using intermediary float here is best: newTimeBig might be a huge number, and below about 2bpm (so not
		// that low), multiplying it by timeSinceLastTimerTick can overflow a uint64_t
		timeTilNextTimerTick = (float)timeTilNextTimerTick * newTimeBig / timePerTimerTickBig;

		playbackHandler.timeNextTimerTickBig = (uint64_t)(AudioEngine::audioSampleTimer + timeTilNextTimerTick) << 32;
	}

	timePerTimerTickBig = newTimeBig;

	divideByTimePerTimerTick = ((uint64_t)1 << 63) / ((newTimeBig * 3) >> 1);

	// Reschedule upcoming swung, MIDI and trigger clock out ticks
	if (currentSong == this && playbackHandler.isInternalClockActive()) {
		playbackHandler.scheduleSwungTickFromInternalClock();
		if (cvEngine.isTriggerClockOutputEnabled()) {
			playbackHandler.scheduleTriggerClockOutTick();
		}
		if (playbackHandler.currentlySendingMIDIOutputClocks()) {
			playbackHandler.scheduleMIDIClockOutTick();
		}
	}
}

bool Song::hasAnySwing() {
	return (swingAmount != 0);
}

void Song::resyncLFOs(bool reset_state) {

	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (reset_state || thisOutput->getActiveClip()) {
			thisOutput->resyncLFOs(reset_state);
		}
		// Yes, do it even for Clips that aren't actually "playing" / active in the Song
	}
}

NoteRow* Song::findNoteRowForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip) {

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its clipInstances, which otherwise is a nice time-saver

	// For each Clip in session and arranger for specific Output - but if currentlySwappingInstrument, use master
	// list for arranger Clips
	ClipArray* clipArray = &sessionClips;
	bool doingClipsProvidedByOutput = false;
decideNumElements:
	int32_t numElements = clipArray->getNumElements();
	// TODO: Should use AllClips(), but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		InstrumentClip* instrumentClip;
		if (!doingClipsProvidedByOutput) {
			Clip* clip = clipArray->getClipAtIndex(c);
			if (clip == stopTraversalAtClip) {
				return nullptr;
			}
			if (clip->output != kit) {
				continue;
			}
			instrumentClip = (InstrumentClip*)clip;
		}
		else {
			ClipInstance* clipInstance = kit->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			instrumentClip = (InstrumentClip*)clipInstance->clip;
		}

		NoteRow* noteRow = instrumentClip->getNoteRowForDrum(drum);
		if (noteRow) {
			return noteRow;
		}
	}
	if (!doingClipsProvidedByOutput && clipArray == &sessionClips) {
		if (outputClipInstanceListIsCurrentlyInvalid) {
			clipArray = &arrangementOnlyClips;
			goto decideNumElements;
		}
		else {
			doingClipsProvidedByOutput = true;
			numElements = kit->clipInstances.getNumElements();
			goto traverseClips;
		}
	}

	return nullptr;
}

ParamManagerForTimeline* Song::findParamManagerForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip) {
	NoteRow* noteRow = findNoteRowForDrum(kit, drum, stopTraversalAtClip);
	if (!noteRow) {
		return nullptr;
	}
	return &noteRow->paramManager;
}

void Song::setupPatchingForAllParamManagersForDrum(SoundDrum* drum) {

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its clipInstances, which otherwise is a nice time-saver

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// We don't know the Kit / Instrument. That's unfortunate. We'll work it out if we can
	Output* output = nullptr;

	// For each Clip in session and arranger for specific Output - but if currentlySwappingInstrument, use master
	// list for arranger Clips
	ClipArray* clipArray = &sessionClips;
	bool doingClipsProvidedByOutput = false;
decideNumElements:
	int32_t numElements = clipArray->getNumElements();
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		InstrumentClip* instrumentClip;
		if (!doingClipsProvidedByOutput) {
			Clip* clip = clipArray->getClipAtIndex(c);

			if (output) {
				if (clip->output != output) {
					continue;
				}
			}
			else {
				if (clip->output->type != OutputType::KIT) {
					continue;
				}
			}

			instrumentClip = (InstrumentClip*)clip;
		}
		else {
			ClipInstance* clipInstance = output->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			instrumentClip = (InstrumentClip*)clipInstance->clip;
		}

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);

		ModelStackWithNoteRow* modelStackWithNoteRow =
		    instrumentClip->getNoteRowForDrum(modelStackWithTimelineCounter, drum);

		NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
		if (noteRow) {
			if (!output) {
				output =
				    instrumentClip->output; // The "if" check at the start should be unnecessary... but just in case.
			}

			if (noteRow->paramManager.containsAnyMainParamCollections()) {

				ModelStackWithParamCollection* modelStackWithParamCollection = noteRow->paramManager.getPatchCableSet(
				    modelStackWithNoteRow->addOtherTwoThings(drum, &noteRow->paramManager));

				((PatchCableSet*)modelStackWithParamCollection->paramCollection)
				    ->setupPatching(modelStackWithParamCollection);
			}
		}
	}

	// If we just finished iterating the sessionClips, we next want to do the arrangementOnlyClips.
	if (!doingClipsProvidedByOutput && clipArray == &sessionClips) {
		// If Instrument is currently being "swapped", or if we still don't actually know the Output, then we have
		// to do things the slow way and search every arrangementOnlyClip
		if (outputClipInstanceListIsCurrentlyInvalid || !output) {
			clipArray = &arrangementOnlyClips;
			goto decideNumElements;
		}

		// Or more ideally, we would have found the Output along the way, so we can just grab its arrangement-only
		// Clips directly from it
		else {
			doingClipsProvidedByOutput = true;
			numElements = output->clipInstances.getNumElements();
			goto traverseClips;
		}
	}
}

void Song::setupPatchingForAllParamManagersForInstrument(SoundInstrument* sound) {

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its clipInstances, which otherwise is a nice time-saver

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithModControllable* modelStack = setupModelStackWithSong(modelStackMemory, this)
	                                                ->addTimelineCounter(nullptr)
	                                                ->addModControllableButNoNoteRow(sound);

	// For each Clip in session and arranger for specific Output
	int32_t numElements = sessionClips.getNumElements();
	bool doingArrangementClips = false;
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = sessionClips.getClipAtIndex(c);
			if (clip->output != sound) {
				continue;
			}
		}
		else {
			ClipInstance* clipInstance = sound->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		modelStack->setTimelineCounter(clip);
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addParamManager(&clip->paramManager);
		ModelStackWithParamCollection* modelStackWithParamCollection =
		    clip->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

		((PatchCableSet*)modelStackWithParamCollection->paramCollection)->setupPatching(modelStackWithParamCollection);
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = sound->clipInstances.getNumElements();
		goto traverseClips;
	}
}

void Song::grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForInstrument(
    MIDICable& cable, SoundInstrument* instrument) {

	if (!cable.hasDefaultVelocityToLevelSet()) {
		return;
	}

	// TODO: backed up ParamManagers?

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its clipInstances, which otherwise is a nice time-saver

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithModControllable* modelStack = setupModelStackWithSong(modelStackMemory, this)
	                                                ->addTimelineCounter(nullptr)
	                                                ->addModControllableButNoNoteRow(instrument);

	// For each Clip in session and arranger for specific Output
	int32_t numElements = sessionClips.getNumElements();
	bool doingArrangementClips = false;
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = sessionClips.getClipAtIndex(c);
			if (clip->output != instrument) {
				continue;
			}
		}
		else {
			ClipInstance* clipInstance = instrument->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		modelStack->setTimelineCounter(clip);
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addParamManager(&clip->paramManager);
		ModelStackWithParamCollection* modelStackWithParamCollection =
		    clip->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

		PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

		patchCableSet->grabVelocityToLevelFromMIDICable(cable);
		patchCableSet->setupPatching(modelStackWithParamCollection);
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = instrument->clipInstances.getNumElements();
		goto traverseClips;
	}
}

// kit is required, fortunately. Unlike some of the other "for drum" functions here.
void Song::grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForDrum(MIDICable& cable, SoundDrum* drum,
                                                                                      Kit* kit) {

	if (!cable.hasDefaultVelocityToLevelSet()) {
		return;
	}

	// TODO: backed up ParamManagers?

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its clipInstances, which otherwise is a nice time-saver

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// For each Clip in session and arranger for specific Output
	int32_t numElements = sessionClips.getNumElements();
	bool doingArrangementClips = false;
	// TODO: Should use AllClips but less obvious, so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = sessionClips.getClipAtIndex(c);
			if (clip->output != kit) {
				continue;
			}
		}
		else {
			ClipInstance* clipInstance = kit->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		ModelStackWithNoteRow* modelStackWithNoteRow =
		    ((InstrumentClip*)clip)->getNoteRowForDrum(modelStackWithTimelineCounter, drum);
		NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
		if (!noteRow) {
			continue;
		}

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStackWithNoteRow->addModControllable((SoundDrum*)drum)->addParamManager(&noteRow->paramManager);

		ModelStackWithParamCollection* modelStackWithParamCollection =
		    noteRow->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

		PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

		patchCableSet->grabVelocityToLevelFromMIDICable(cable);
		patchCableSet->setupPatching(modelStackWithParamCollection);
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = kit->clipInstances.getNumElements();
		goto traverseClips;
	}
}

void Song::grabVelocityToLevelFromMIDICableAndSetupPatchingForEverything(MIDICable& cable) {
	// if (!device->hasDefaultVelocityToLevelSet()) return; // In this case, we'll take 0 to actually mean zero.

	// TODO: backed up ParamManagers?

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its clipInstances, which otherwise is a nice time-saver

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (Clip* clip : AllClips::everywhere(this)) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		Output* output = clip->output;

		if (output->type == OutputType::SYNTH) {
			SoundInstrument* synth = (SoundInstrument*)output;
			if (synth->midiInput.containsSomething() && synth->midiInput.cable == &cable) {

				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStackWithTimelineCounter->addModControllableButNoNoteRow(synth)->addParamManager(
				        &clip->paramManager);

				ModelStackWithParamCollection* modelStackWithParamCollection =
				    clip->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

				PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;
				patchCableSet->grabVelocityToLevelFromMIDICable(cable);

				patchCableSet->setupPatching(modelStackWithParamCollection);
			}
		}

		else if (output->type == OutputType::KIT) {
			Kit* kit = (Kit*)output;

			for (Drum* drum = kit->firstDrum; drum; drum = drum->next) {
				if (drum->type == DrumType::SOUND && drum->midiInput.containsSomething()
				    && drum->midiInput.cable == &cable) {

					ModelStackWithNoteRow* modelStackWithNoteRow =
					    ((InstrumentClip*)clip)->getNoteRowForDrum(modelStackWithTimelineCounter, drum);
					NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
					if (!noteRow) {
						continue;
					}

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStackWithNoteRow->addModControllable((SoundDrum*)drum)
					        ->addParamManager(&noteRow->paramManager);

					ModelStackWithParamCollection* modelStackWithParamCollection =
					    noteRow->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

					PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

					patchCableSet->grabVelocityToLevelFromMIDICable(cable);
					patchCableSet->setupPatching(modelStackWithParamCollection);
				}
			}
		}
	}
}

Scale Song::cycleThroughScales() {
	auto startScale = getCurrentScale();
	auto currentScale = startScale;
	auto newScale = currentScale;
	// Try next scale until one works, or we've tried all.
	// NUM_PRESET_SCALES stands for the user scale.
	do {
		newScale = static_cast<Scale>(mod(newScale + 1, NUM_PRESET_SCALES + 1));
		if (newScale == USER_SCALE || !disabledPresetScales[newScale]) {
			currentScale = setScale(newScale);
		}
	} while (newScale != currentScale && newScale != startScale);
	return newScale;
}

/// Returns CUSTOM_SCALE_WITH_MORE_THAN_7_NOTES we can't use the newScale
Scale Song::setScale(Scale newScale) {
	// Make sure newScale is a legal one
	if (0 <= newScale && newScale < NUM_PRESET_SCALES && setScaleNotes(presetScaleNotes[newScale])) {
		return newScale;
	}
	else if (newScale == NUM_PRESET_SCALES && !userScaleNotes.isEmpty() && setScaleNotes(userScaleNotes)) {
		return newScale;
	}
	else {
		return NO_SCALE;
	}
}

bool Song::setScaleNotes(NoteSet newScaleNotes) {
	newScaleNotes.add(0); // ensure root

	ScaleChange changes;

	// Scales of up to 7 notes: every note moves by its degree letter (1st, b3rd, ...), so this never refuses, and
	// notes whose letter the new scale lacks keep their pitch (see model/scale/scale_degrees.h).
	if (std::optional<ScaleChange> byLetter = deluge::scale_degrees::letterChange(key, newScaleNotes)) {
		changes = *byLetter;
	}
	else {
		// User scales with more than 7 notes have no letters: map by index with the mapper.
		//
		// Always count the root note as present, to avoid changing the root note when cycling scales.
		//
		// Note: it is important we always use the actual notes, instead of eg. picking all scale notes
		// when transforming between scales of same size - otherwise scale transformations don't necessarily
		// remain reversible across sizes, even if the user didn't change the notes used.
		NoteSet notesWithinOctavePresent = anchorsInScaleModeClips(key);
		notesWithinOctavePresent.add(0);

		// A pitch-preserving change (below) leaves more pitch classes in use than the scale has degrees, which a
		// mapping of degrees never does. If we find that, and all of them are in the new scale, nothing needs to
		// move: this takes such a state back to the scale it came from with every note where it was.
		NoteSet allPitches = notesInScaleModeClips();
		bool nothingNeedsToMove = allPitches.isSubsetOf(newScaleNotes) && allPitches.count() > key.modeNotes.count();

		if (nothingNeedsToMove || notesWithinOctavePresent.scaleSize() > newScaleNotes.scaleSize()) {
			// Either nothing needs to move, or the new scale cannot fit the notes of the old one, so the mapper has
			// no degrees to put them on. Keep every pitch and just swap the scale around the notes; those not in the
			// new scale become accidentals, which are derived from pitch and key.
			changes.source = key.modeNotes;
			changes.target = newScaleNotes;
		}
		else if (!scaleMapper.computeChangeFrom(notesWithinOctavePresent, key.modeNotes, newScaleNotes, changes)) {
			return false;
		}
	}

	replaceMusicalMode(changes, true, AccidentalHandling::FOLLOW_ANCHOR);

	key.modeNotes = newScaleNotes;

	// Save possible user scale
	if (isUserScale(newScaleNotes)) {
		userScaleNotes = newScaleNotes;
	}

	return true;
}

bool Song::hasUserScale() {
	return !userScaleNotes.isEmpty();
}

Scale Song::getCurrentScale() {
	return getScale(key.modeNotes);
}

// What does this do exactly, again?
void Song::ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Sound* sound) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);
		instrumentClip->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithTimelineCounter, sound);
	}
}

void Song::setTempoFromNumSamples(double newTempoSamples, bool shouldLogAction) {
	uint64_t newTimePerTimerTickBig;

	if (newTempoSamples >= (double)4294967296) {
		newTimePerTimerTickBig = -1; // Sets it to maximum unsigned 64-bit int32_t
	}
	else {
		newTimePerTimerTickBig = newTempoSamples * 4294967296 + 0.5;
		if ((newTimePerTimerTickBig >> 32) < kMinTimePerTimerTick) {
			newTimePerTimerTickBig = (uint64_t)kMinTimePerTimerTick << 32;
		}
	}

	setTimePerTimerTick(newTimePerTimerTickBig, shouldLogAction);
}

void Song::setBPM(float tempoBPM, bool shouldLogAction) {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    setupModelStackWithSongAsTimelineCounter(modelStackMemory);
	auto tempoParam = getModelStackWithParam(modelStackWithThreeMainThings, params::UnpatchedGlobal::UNPATCHED_TEMPO);
	// record it with accuracy of .01. Max tempo is about 20 000bpm so this should fit fine
	auto intTempo = (int32_t)(tempoBPM * 100);
	int32_t pos = -1;   // means use the live position
	int32_t length = 0; // means record at live position

	// if you're holding a pad in arranger view and external clock is not active
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && !playbackHandler.isExternalClockActive()) [[unlikely]] {
		// Edit the tempo BPM for a specific point on the timeline (e.g. by holding on
		// a grid timeline pad while moving tempo encoder in arranger view).
		//
		// This fills in the tempo automation on the timeline with "tempoBPM" from
		// "pos" until the next automation event.
		uint32_t x_scroll = currentSong->xScroll[NAVIGATION_ARRANGEMENT];
		int32_t x_zoom = currentSong->xZoom[NAVIGATION_ARRANGEMENT];
		pos = arrangerView.getPosFromSquare(arrangerView.xPressed, x_scroll, x_zoom);
		length = std::min<int32_t>(tempoParam->autoParam->getDistanceToNextNode(tempoParam, pos, false),
		                           arrangerView.getMaxLength());
	}

	int64_t scalar_before = tempoParam->autoParam->getUnclampedClipValue();
	uint64_t ticks_before = timePerTimerTickBig;
	// Song loading and initialization reconcile the live tempo without editing the saved scalar.
	// Otherwise a held arranger pad writes automation over its region, and user edits set the
	// scalar, or override or record absolute tempo automation, and request undo logging.
	if (length == 0 && !shouldLogAction) {
		tempoParam->autoParam->setCurrentValueWithNoReversionOrRecording(tempoParam, intTempo);
	}
	else {
		tempoParam->paramCollection->setValueFromControl(intTempo, tempoParam, pos, length);
	}
	setBPMInner(tempoBPM, false);
	if (shouldLogAction) {
		actionLogger.recordTempoChange(ticks_before, timePerTimerTickBig, &scalar_before);
	}
}

void Song::clearTempoAutomation() {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    setupModelStackWithSongAsTimelineCounter(modelStackMemory);
	auto tempoParam = getModelStackWithParam(modelStackWithThreeMainThings, params::UnpatchedGlobal::UNPATCHED_TEMPO);
	int32_t pos = -1; // means use the live position
	Action* action = actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::ALLOWED);
	tempoParam->autoParam->deleteAutomation(action, tempoParam);
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_AUTOMATION_CLEARED));
}

void Song::setBPMInner(float tempoBPM, bool shouldLogAction) {
	// Keep the clock period positive, whatever tempo a damaged file holds.
	tempoBPM = std::max(tempoBPM, 0.01f);
	if (insideWorldTickMagnitude > 0) {
		tempoBPM *= ((uint32_t)1 << (insideWorldTickMagnitude));
	}
	double timePerTimerTick = (double)110250 / tempoBPM;
	if (insideWorldTickMagnitude < 0) {
		timePerTimerTick *= ((uint32_t)1 << (-insideWorldTickMagnitude));
	}
	setTempoFromNumSamples(timePerTimerTick, shouldLogAction);
}

void Song::setTempoFromParams(int32_t magnitude, int8_t whichValue, bool shouldLogAction) {
	float newBPM = metronomeValuesBPM[whichValue];
	magnitude += getInputTickMagnitude();
	if (magnitude > 0) {
		newBPM /= ((uint32_t)1 << magnitude);
	}
	else if (magnitude < 0) {
		newBPM *= ((uint32_t)1 << (0 - magnitude));
	}

	setBPM(newBPM, shouldLogAction);
}

void Song::deleteClipObject(Clip* clip, bool songBeingDestroyedToo, InstrumentRemoval instrumentRemovalInstruction) {

	if (!songBeingDestroyedToo) {
		// Callers must remove any ClipInstances referencing this Clip first, or the arrangement is left pointing at
		// freed memory - and pickAnActiveClipIfPossible() would pick this Clip back up mid-destruction (E411/E412).
		if (clip->output && clip->output->clipHasInstance(clip)) {
			FREEZE_WITH_ERROR("E455");
			// If resumed, remove them ourselves rather than leave them dangling
			clip->output->deleteAnyInstancesOfClip(clip);
		}

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, this, clip);

		clip->prepareForDestruction(modelStack, instrumentRemovalInstruction);
	}

#if ALPHA_OR_BETA_VERSION
	if (clip->type == ClipType::AUDIO) {
		if (((AudioClip*)clip)->recorder) {
			FREEZE_WITH_ERROR("i001"); // Trying to diversify Qui's E278
		}
	}
#endif

	void* toDealloc = dynamic_cast<void*>(clip);
	clip->~Clip();
	delugeDealloc(toDealloc);
}

int32_t Song::getMaxMIDIChannelSuffix(int32_t channel) {
	if (channel >= 16) {
		return -1; // MPE zones - just don't do freakin suffixes?
	}

	bool* inUse = (bool*)shortStringBuffer; // Only actually needs to be 27 long
	memset(inUse, 0, 27);

	int32_t maxSuffix = -2;

	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type == OutputType::MIDI_OUT) {
			MIDIInstrument* instrument = (MIDIInstrument*)output;
			if (instrument->getChannel() == channel) {
				int32_t suffix = instrument->channelSuffix;
				if (suffix < -1 || suffix >= 26) {
					continue; // Just for safety
				}
				inUse[suffix + 1] = true;
				if (suffix > maxSuffix) {
					maxSuffix = suffix;
				}
			}
		}
	}

	// Find first empty suffix
	for (int32_t s = -1; s < 26; s++) {
		if (!inUse[s + 1]) {
			if (s < maxSuffix) {
				return maxSuffix;
			}
			else {
				return s;
			}
		}
	}

	// If here, they're all full up - that's not great
	return 25; // "Z"
}

bool Song::getAnyClipsSoloing() const {
	return anyClipsSoloing;
}

void Song::reassessWhetherAnyClipsSoloing() {
	anyClipsSoloing = false;

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (clip->soloingInSessionMode) {
			anyClipsSoloing = true;
			return;
		}
	}
}

void Song::turnSoloingIntoJustPlaying(bool getRidOfArmingToo) {
	if (!anyClipsSoloing) {
		if (getRidOfArmingToo) {

			// Just get rid of arming
			for (int32_t l = 0; l < sessionClips.getNumElements(); l++) {
				Clip* loopable = sessionClips.getClipAtIndex(l);
				if (loopable->launchStyle == LaunchStyle::DEFAULT
				    && currentSong->sections[loopable->section].num_repetitions != -2) {
					loopable->armState = ArmState::OFF;
				}
			}
		}
		return;
	}

	// Stop all other playing-but-not-soloing Clips, and turn all soloing Clip into playing Clip!
	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		clip->activeIfNoSolo = clip->soloingInSessionMode;
		clip->soloingInSessionMode = false;

		if (getRidOfArmingToo) {
			if (clip->launchStyle != LaunchStyle::FILL && clip->launchStyle != LaunchStyle::ONCE) {
				clip->armState = ArmState::OFF;
			}
		}
	}

	anyClipsSoloing = false;
}

float Song::getTimePerTimerTickFloat() {
	return (float)timePerTimerTickBig / 4294967296;
}

uint32_t Song::getTimePerTimerTickRounded() {
	return (uint64_t)((uint64_t)timePerTimerTickBig + (uint64_t)(uint32_t)2147483648uL) >> 32; // Rounds
}

void Song::addOutput(Output* output, bool atStart) {

	if (atStart) {
		output->next = firstOutput;
		firstOutput = output;

		arrangementYScroll++;
	}
	else {
		Output** prevPointer = &firstOutput;
		while (*prevPointer) {
			prevPointer = &(*prevPointer)->next;
		}
		*prevPointer = output;
		output->next = nullptr;
	}
	trackStateChanged(); // Tracks renumbered

	if (output->soloingInArrangementMode) {
		anyOutputsSoloingInArrangement = true;
	}

	// Must resync LFOs - these (if synced) will roll even when no activeClip
	if (this == currentSong) {
		output->resyncLFOs();
	}
}

// Make sure you first free all the Instrument's voices before calling this!
void Song::deleteOutputThatIsInMainList(
    Output* output,
    bool stopAnyAuditioningFirst // Usually true, but if deleting while loading a Song due to invalid data, we don't
                                 // want this, and it'd cause an error.
) {

	removeOutputFromMainList(output, stopAnyAuditioningFirst);

	output->prepareForHibernationOrDeletion();
	deleteOutput(output);
}

// Returns index, or -1 if error
int32_t Song::removeOutputFromMainList(
    Output* output,
    bool stopAnyAuditioningFirst // Usually true, but if deleting while loading a Song due to invalid data, we don't
                                 // want this, and it'd cause an error.
) {
	bool wasSoloing = output->soloingInArrangementMode;
	bool seenAnyOtherSoloing = false;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	if (stopAnyAuditioningFirst) { // See comment above.
		output->stopAnyAuditioning(modelStack);
	}

	// Remove the Output from the main list
	Output** prevPointer;
	int32_t outputIndex = 0;
	for (prevPointer = &firstOutput; *prevPointer != output; prevPointer = &(*prevPointer)->next) {
		if (*prevPointer == nullptr) {
			return -1; // Shouldn't be necessary, but better to safeguard
		}

		if ((*prevPointer)->soloingInArrangementMode) {
			seenAnyOtherSoloing = true;
		}
		outputIndex++;
	}

	*prevPointer = output->next;
	trackStateChanged(); // Tracks renumbered

	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;

	int32_t bottomYDisplay = -arrangementYScroll;
	int32_t topYDisplay = bottomYDisplay + getNumOutputs();

	bottomYDisplay = std::max(0_i32, bottomYDisplay);
	topYDisplay = std::min(kDisplayHeight - 1, topYDisplay);

	int32_t yDisplay = outputIndex - arrangementYScroll;

	if (yDisplay - bottomYDisplay < topYDisplay - yDisplay) {
		arrangementYScroll--;
	}

	// If the removed Output was soloing, and we haven't yet seen any other soloing Outputs, we'd better check out
	// the rest
	if (wasSoloing && !seenAnyOtherSoloing) {
		anyOutputsSoloingInArrangement = false;
		for (; *prevPointer; prevPointer = &(*prevPointer)->next) {
			if ((*prevPointer)->soloingInArrangementMode) {
				anyOutputsSoloingInArrangement = true;
				goto allDone;
			}
		}
	}

allDone:
	return outputIndex;
}

// Hibernates or deletes old one.
// Any audio routine calls that happen during the course of this function won't have access to either the old or new
// Instrument, because neither will be in the master list when they happen
void Song::replaceInstrument(Instrument* oldOutput, Instrument* newOutput, bool keepNoteRowsWithMIDIInput) {
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput == newOutput) {
			display->cancelPopup();
			FREEZE_WITH_ERROR("i009");
		}
	}

	// We don't detach the Instrument's activeClip here anymore. This happens in InstrumentClip::changeInstrument(),
	// called below. If we changed it here, near-future calls to the audio routine could cause new voices to be
	// sounded, with no later unassignment.

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	oldOutput->stopAnyAuditioning(modelStack);

	// Remove the oldInstrument from the list of Instruments
	Output** prevPointer;
	for (prevPointer = &firstOutput; *prevPointer != oldOutput; prevPointer = &(*prevPointer)->next) {}
	newOutput->next = oldOutput->next;
	*prevPointer = oldOutput->next;

	Clip* favourClipForCloningParamManager = nullptr;

	// Migrate input MIDI channel / device. Putting this up here before any calls to changeInstrument() is good,
	// because then if a default velocity is set, for the MIDIDevice, that gets grabbed by the Clip's ParamManager
	// during that call.
	((Instrument*)newOutput)->midiInput = ((Instrument*)oldOutput)->midiInput;
	((Instrument*)oldOutput)->midiInput.clear();

	// if we're replacing the same output type
	if (newOutput->type == oldOutput->type) {
		// exclude MIDI and CV instruments from this
		// only audio instruments have a midi knob array
		if (newOutput->type == OutputType::SYNTH || newOutput->type == OutputType::KIT) {
			// Migrate any midi learned params for synth and kit clip preset changes
			// For kit clips it will migrate only kit affect entire midi learned params
			// Scenario:
			// - you create a clip
			// - you midi learn a controller to that clip's params
			// - you then go to change the preset for that clip
			// - you expect that you can continue controlling the same params for the new preset
			auto* old_mca = static_cast<ModControllableAudio*>(oldOutput->toModControllable());
			if (old_mca != nullptr) {
				size_t num_knobs = old_mca->midi_knobs.size();
				if (num_knobs > 0) {
					auto& new_mca = static_cast<ModControllableAudio&>(*newOutput->toModControllable());
					new_mca.midi_knobs.clear();
					std::swap(new_mca.midi_knobs, old_mca->midi_knobs);
					old_mca->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(this);
				}
			}
		}
	}

	outputClipInstanceListIsCurrentlyInvalid = true;

	// Tell all the Clips to change their Instrument.
	// For each Clip in session and arranger for specific Output...
	int32_t numElements = sessionClips.getNumElements();
	bool doingArrangementClips = false;
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = sessionClips.getClipAtIndex(c);
			if (clip->output != oldOutput) {
				continue;
			}
		}
		else {
			ClipInstance* clipInstance = oldOutput->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		if (oldOutput->type != OutputType::AUDIO) {
			InstrumentClip* instrumentClip = (InstrumentClip*)clip;

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			Error error = instrumentClip->changeInstrument(
			    modelStackWithTimelineCounter, newOutput, nullptr, InstrumentRemoval::NONE,
			    (InstrumentClip*)favourClipForCloningParamManager, keepNoteRowsWithMIDIInput,
			    true); // Will call audio routine
			           // TODO: deal with errors!
		}

		// If this is the first Clip we dealt with, tell all the rest of the Clips to just clone it from this one
		// (if there isn't already a ParamManager backed up in memory for them)
		if (!favourClipForCloningParamManager) {
			favourClipForCloningParamManager = clip;
		}
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = oldOutput->clipInstances.getNumElements();
		goto traverseClips;
	}

	// Migrate all ClipInstances from oldInstrument to newInstrument
	newOutput->clipInstances.swapStateWith(&oldOutput->clipInstances);

	outputClipInstanceListIsCurrentlyInvalid = false;

	// Copy default velocity
	newOutput->defaultVelocity = oldOutput->defaultVelocity;

	newOutput->colour = oldOutput->colour;
	oldOutput->colour = 0;

	newOutput->mutedInArrangementMode = oldOutput->mutedInArrangementMode;
	oldOutput->mutedInArrangementMode = false;

	newOutput->soloingInArrangementMode = oldOutput->soloingInArrangementMode;
	oldOutput->soloingInArrangementMode = false;

	newOutput->armedForRecording = oldOutput->armedForRecording;
	oldOutput->armedForRecording = false;

	newOutput->setUSBBus(oldOutput->getUSBBus());
	oldOutput->setUSBBus(0);

	newOutput->takeTrackLinkFrom(*oldOutput);

	retargetRecordingFromReferences(oldOutput, newOutput);

	// Properly do away with the oldInstrument
	deleteOrAddToHibernationListOutput(oldOutput);

	// Put the newInstrument into the master list
	*prevPointer = newOutput;

	trackStateChanged(); // Tracks renumbered
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

// NOTE: for Instruments not currently in any list
void Song::deleteOrAddToHibernationListOutput(Output* output) {
	// If un-edited (which will include all CV Instruments, and any MIDI without mod knob assignments)
	if (output->type == OutputType::AUDIO || output->type == OutputType::CV || !((Instrument*)output)->editedByUser) {
		output->prepareForHibernationOrDeletion();
		deleteOutput(output);
	}

	// Otherwise, hibernate it
	else {
		// Hibernated instruments stay allocated but leave the active output list, so audio tracks must stop targeting
		// them (they'd be saved as the wrong track).
		clearRecordingFromReferencesTo(output);
		addInstrumentToHibernationList((Instrument*)output);
	}
}

// NOTE: for Instruments currently in the main list
void Song::deleteOrHibernateOutput(Output* output) {
	// If edited (which won't include any CV Instruments), just hibernate it. Only allowed for audio Instruments
	if (output->type != OutputType::CV && output->type != OutputType::AUDIO) {
		Instrument* instrument = (Instrument*)output;
		if (!instrument->editedByUser) {
			goto deleteIt;
		}

		moveInstrumentToHibernationList(instrument);
	}

	// Otherwise, we can delete it
	else {
deleteIt:
		deleteOutputThatIsInMainList(output);
	}
}

// Call before an Output is destructed. Output only remembers the one AudioOutput that monitors it, but any number of
// AudioOutputs can be recording from it (a cloned overdub copies the pointer without taking over the monitoring), and
// each of those would be left pointing at freed memory.
void Song::clearRecordingFromReferencesTo(Output* output) {
	for (Output* other = firstOutput; other; other = other->next) {
		if (other != output && other->getOutputRecordingFrom() == output) {
			other->clearRecordingFrom();
		}
	}
}

// When an output is replaced (preset change, output type change), every track recording from it follows to the new one,
// not just the one monitoring it. Otherwise the rest are left on an output that's about to be deleted or hibernated.
void Song::retargetRecordingFromReferences(Output* oldOutput, Output* newOutput) {
	for (Output* other = firstOutput; other; other = other->next) {
		if (other != oldOutput && other->type == OutputType::AUDIO && other->getOutputRecordingFrom() == oldOutput) {
			static_cast<AudioOutput*>(other)->setOutputRecordingFrom(newOutput);
		}
	}
}

void Song::deleteOutput(Output* output) {
	clearRecordingFromReferencesTo(output);
	for (int y = 0; y < 8; y++) {
		auto& m = sessionMacros[y];
		if (m.kind == OUTPUT_CYCLE && m.output == output) {
			m.kind = NO_MACRO;
		}
	}

	output->deleteBackedUpParamManagers(this);
	checkNothingBoundToBaselinesOf(output);
	Browser::forgetOutput(output);
	void* toDealloc = dynamic_cast<void*>(output);
	output->~Output();
	delugeDealloc(toDealloc);
}

void Song::moveInstrumentToHibernationList(Instrument* instrument) {

	// Hibernated instruments stay allocated but leave the active output list, so audio tracks must stop targeting them.
	clearRecordingFromReferencesTo(instrument);

	removeOutputFromMainList(instrument);

	if (instrument->type == OutputType::MIDI_OUT) {
		setHibernatingMIDIInstrument((MIDIInstrument*)instrument);
	}
	else {
		addInstrumentToHibernationList(instrument);
	}
}

void Song::addInstrumentToHibernationList(Instrument* instrument) {
	instrument->prepareForHibernationOrDeletion();
	instrument->next = firstHibernatingInstrument;
	firstHibernatingInstrument = instrument;
	instrument->setActiveClip(nullptr); // Just be sure!
	instrument->inValidState = false;
}

void Song::removeInstrumentFromHibernationList(Instrument* instrument) {

	// Remove the Instrument from the list of Instruments of this type
	Instrument** prevPointer;
	for (prevPointer = &firstHibernatingInstrument; *prevPointer != instrument;
	     prevPointer = (Instrument**)&(*prevPointer)->next) {
		if (*prevPointer == nullptr) {
			return; // Shouldn't be necessary, but better to safeguard
		}
	}

	*prevPointer = (Instrument*)instrument->next;
}

void Song::deleteOrHibernateOutputIfNoClips(Output* output) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	output->pickAnActiveClipIfPossible(modelStack, true, PgmChangeSend::ONCE, false);

	// If no other Clips have this Output...
	if (!output->getActiveClip()) {
		deleteOrHibernateOutput(output);
	}
}

void Song::deleteHibernatingInstrumentWithSlot(OutputType outputType, char const* name) {

	// Remove the Instrument from the list of Instruments of this type
	Instrument** prevPointer = &firstHibernatingInstrument;
	while (true) {
		Instrument* instrument = *prevPointer;

		if (instrument == nullptr) {
			return; // Shouldn't be necessary, but better to safeguard
		}

		if (instrument->type == outputType) {

			if (!strcasecmp(name, instrument->name.get())) {
				*prevPointer = (Instrument*)instrument->next;

				deleteOutput(instrument);

				return;
			}
		}

		prevPointer = (Instrument**)&instrument->next;
	}
}

void Song::markAllInstrumentsAsEdited() {
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			continue;
		}

		Instrument* instrument = (Instrument*)output;
		bool shouldMoveToEmptySlot = false; // Deprecated. See newer branch.
		instrument->beenEdited(shouldMoveToEmptySlot);
	}
}

// used with the renameOutputUI class to check if you're trying to rename an output to the same
// name as another output
AudioOutput* Song::getAudioOutputFromName(std::string_view name) {
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->type == OutputType::AUDIO) {
			if (deluge::string::caselessEquals(thisOutput->name.get(), name)) {
				return (AudioOutput*)thisOutput;
			}
		}
	}
	return nullptr;
}

// You can put name as NULL if it's MIDI or CV
Instrument* Song::getInstrumentFromPresetSlot(OutputType outputType, int32_t channel, int32_t channelSuffix,
                                              char const* name, char const* dirPath, bool searchHibernating,
                                              bool searchNonHibernating) {

	if (searchNonHibernating) {
		for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
			bool match = thisOutput->matchesPreset(outputType, channel, channelSuffix, name, dirPath);
			if (match) {
				return (Instrument*)thisOutput;
			}
		}
	}

	if (searchHibernating) {
		for (Output* thisOutput = firstHibernatingInstrument; thisOutput; thisOutput = thisOutput->next) {
			bool match = thisOutput->matchesPreset(outputType, channel, channelSuffix, name, dirPath);
			if (match) {
				return (Instrument*)thisOutput;
			}
		}
	}

	return nullptr;
}

int32_t Song::getOutputIndex(Output* output) {
	int32_t count = 0;
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput == output) {
			return count;
		}
		count++;
	}

	return 0; // fail
}

Output* Song::getOutputFromIndex(int32_t index) {
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (!index) {
			return thisOutput;
		}
		index--;
	}

	return firstOutput; // fail
}

int32_t Song::getNumOutputs() {
	int32_t count = 0;
	for (Output* output = firstOutput; output; output = output->next) {
		count++;
	}
	return count;
}

void Song::reassessWhetherAnyOutputsSoloingInArrangement() {
	anyOutputsSoloingInArrangement = false;
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->soloingInArrangementMode) {
			anyOutputsSoloingInArrangement = true;
			return;
		}
	}
}

bool Song::getAnyOutputsSoloingInArrangement() {
	return anyOutputsSoloingInArrangement;
}

void Song::setupPatchingForAllParamManagers() {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);

		// TODO: we probably don't need to call this so often anymore?
		AudioEngine::routineWithClusterLoading();
		AudioEngine::logAction("aaa4.26");
		((Instrument*)instrumentClip->output)->setupPatching(modelStackWithTimelineCounter);
		AudioEngine::logAction("aaa4.27");
	}
}

namespace {
/// An output's ModControllableAudio, or null if it isn't one that makes sound itself
PLACE_SDRAM_TEXT ModControllableAudio* modControllableAudioOf(Output& output) {
	if (output.type != OutputType::SYNTH && output.type != OutputType::KIT && output.type != OutputType::AUDIO) {
		return nullptr;
	}
	return static_cast<ModControllableAudio*>(output.toModControllable());
}

/// Calls visit(owner) for only, or without only for every synth, kit, kit row's drum and audio output in the song. Not
/// for the song's own GlobalEffectable
template <typename Visit>
PLACE_SDRAM_TEXT void visitModControllables(Song& song, ModControllableAudio* only, Visit const& visit) {
	if (only != nullptr) {
		visit(*only);
		return;
	}
	for (Output* list : {song.firstOutput, static_cast<Output*>(song.firstHibernatingInstrument)}) {
		for (Output* output = list; output != nullptr; output = output->next) {
			ModControllableAudio* owner = modControllableAudioOf(*output);
			if (owner == nullptr) {
				continue;
			}
			visit(*owner);
			if (output->type == OutputType::KIT) {
				for (Drum* drum = static_cast<Kit*>(output)->firstDrum; drum != nullptr; drum = drum->next) {
					if (drum->type == DrumType::SOUND) {
						visit(*static_cast<SoundDrum*>(drum));
					}
				}
			}
		}
	}
}

/// Calls visit(owner, paramManager, effectiveLength) for every ParamManager of those visitModControllables() visits:
/// the backed up ones, which instruments without a Clip and a preset just read have, and without only each Clip's and
/// each kit row's
template <typename Visit>
PLACE_SDRAM_TEXT void visitParamManagers(Song& song, ModControllableAudio* only, Visit const& visit) {
	auto visitIfSetUp = [&](ModControllableAudio& owner, ParamManager& paramManager, int32_t effectiveLength) {
		if (paramManager.containsAnyMainParamCollections()) {
			visit(owner, paramManager, effectiveLength);
		}
	};
	for (int32_t i = 0; i < song.backedUpParamManagers.getNumElements(); i++) {
		auto* backedUp = static_cast<BackedUpParamManager*>(song.backedUpParamManagers.getElementAddress(i));
		if (only == nullptr || backedUp->modControllable == only) {
			visitIfSetUp(*backedUp->modControllable, backedUp->paramManager, kMaxSequenceLength);
		}
	}
	// A preset just read has only backed up ones, and the Clip it's for may have no output yet
	if (only != nullptr) {
		return;
	}
	for (Clip* clip : AllClips::everywhere(&song)) {
		ModControllableAudio* owner = modControllableAudioOf(*clip->output);
		if (owner == nullptr) {
			continue;
		}
		visitIfSetUp(*owner, clip->paramManager, clip->loopLength);
		if (clip->output->type == OutputType::KIT) {
			auto* instrumentClip = static_cast<InstrumentClip*>(clip);
			for (int32_t i = 0; i < instrumentClip->noteRows.getNumElements(); i++) {
				NoteRow* noteRow = instrumentClip->noteRows.getElement(i);
				if (noteRow->drum != nullptr && noteRow->drum->type == DrumType::SOUND) {
					visitIfSetUp(*static_cast<SoundDrum*>(noteRow->drum), noteRow->paramManager,
					             noteRow->loopLengthIfIndependent != 0 ? noteRow->loopLengthIfIndependent
					                                                   : clip->loopLength);
				}
			}
		}
	}
}
} // namespace

void Song::resolveLoadedDistortionModes(ModControllableAudio* only) {
	if (only == nullptr) {
		globalEffectable.resolveLoadedDistortionMode(&paramManager);
	}
	visitParamManagers(*this, only, [](ModControllableAudio& owner, ParamManager& params, int32_t /*effectiveLength*/) {
		owner.resolveLoadedDistortionMode(&params);
	});
	// And each one's clippingAmount and learned knobs, whatever ParamManagers it has
	visitModControllables(*this, only, [](ModControllableAudio& owner) { owner.resolveLoadedDistortionMode(nullptr); });
}

PLACE_SDRAM_TEXT void Song::convertLegacyParams(ModControllableAudio* only) {
	const uint32_t tickInverse = divideByTimePerTimerTick;
	// The song's own values aren't bound to its baselines until the end of readFromFile(), which takes them from here
	if (only == nullptr && globalEffectable.legacyConversions != 0) {
		globalEffectable.convertLegacyParams(paramManager, tickInverse, kMaxSequenceLength);
		globalEffectable.legacyConversions = 0;
	}

	bool anyLegacy = false;
	visitModControllables(*this, only, [&](ModControllableAudio& owner) { anyLegacy |= owner.legacyConversions != 0; });
	if (!anyLegacy) {
		return;
	}
	auto visitLegacyParams = [&](auto const& visit) {
		visitParamManagers(*this, only,
		                   [&](ModControllableAudio& owner, ParamManager& params, int32_t effectiveLength) {
			                   if (owner.legacyConversions != 0) {
				                   visit(owner, params, effectiveLength);
			                   }
		                   });
	};
	// Clip values are offsets from the baselines, so they're all detached before any baseline changes, and bound again
	// after, which gives a clip like the preset no offset again
	visitLegacyParams([&](ModControllableAudio& owner, ParamManager& params, int32_t effectiveLength) {
		ModControllableAudio::detachPresetValues(&params);
		owner.convertLegacyParams(params, tickInverse, effectiveLength);
	});
	visitModControllables(*this, only, [&](ModControllableAudio& owner) {
		if (owner.legacyConversions != 0) {
			owner.convertLegacyPresets(tickInverse);
		}
	});
	visitLegacyParams([](ModControllableAudio& owner, ParamManager& params, int32_t /*effectiveLength*/) {
		owner.bindPresetValues(&params);
	});
	visitModControllables(*this, only, [](ModControllableAudio& owner) { owner.legacyConversions = 0; });
}

// Returns NULL if couldn't find one.
// Supply stealInto to have it delete the "backed up" element, putting the contents into stealInto.
ParamManager* Song::getBackedUpParamManagerForExactClip(ModControllableAudio* modControllable, Clip* clip,
                                                        ParamManager* stealInto) {

	uint32_t keyWords[2];
	keyWords[0] = (uint32_t)modControllable;
	keyWords[1] = (uint32_t)clip;

	int32_t iCorrectClip = backedUpParamManagers.searchMultiWordExact(keyWords);

	if (iCorrectClip == -1) {
		return nullptr;
	}

	BackedUpParamManager* elementCorrectClip =
	    (BackedUpParamManager*)backedUpParamManagers.getElementAddress(iCorrectClip);

	if (stealInto) {
		stealInto->stealParamCollectionsFrom(
		    &elementCorrectClip->paramManager,
		    true); // Steal expression params too - if they're here (slightly rare case).
		backedUpParamManagers.deleteAtIndex(iCorrectClip);
		return stealInto;
	}
	else {
		return &elementCorrectClip->paramManager;
	}
}

// If none for the correct Clip, return one for a different Clip - prioritizing NULL Clip.
// Returns NULL if couldn't find one.
// Supply stealInto to have it delete the "backed up" element, putting the contents into stealInto.
ParamManager* Song::getBackedUpParamManagerPreferablyWithClip(ModControllableAudio* modControllable, Clip* clip,
                                                              ParamManager* stealInto) {

	int32_t iAnyClip =
	    backedUpParamManagers.search((uint32_t)modControllable, GREATER_OR_EQUAL); // Search just by first word
	if (iAnyClip >= backedUpParamManagers.getNumElements()) {
		return nullptr;
	}
	BackedUpParamManager* elementAnyClip = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(iAnyClip);
	if (elementAnyClip->modControllable != modControllable) {
		return nullptr; // If nothing with even the correct modControllable at all, get out
	}

	int32_t iCorrectClip;
	BackedUpParamManager* elementCorrectClip;

	if (!clip || elementAnyClip->clip == clip) {
returnFirstForModControllableEvenIfNotRightClip:
		iCorrectClip = iAnyClip;
		elementCorrectClip = elementAnyClip;
	}
	else {
		uint32_t keyWords[2];
		keyWords[0] = (uint32_t)modControllable;
		keyWords[1] = (uint32_t)clip;
		iCorrectClip = backedUpParamManagers.searchMultiWordExact(keyWords, nullptr, iAnyClip + 1);
		if (iCorrectClip == -1) {
			goto returnFirstForModControllableEvenIfNotRightClip;
		}
		elementCorrectClip = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(iCorrectClip);
	}

	if (stealInto) {
		stealInto->stealParamCollectionsFrom(
		    &elementCorrectClip->paramManager,
		    true); // Steal expression params too - if they're here (slightly rare case).
		backedUpParamManagers.deleteAtIndex(iCorrectClip);
		return stealInto;
	}
	else {
		return &elementCorrectClip->paramManager;
	}
}

// Steals stuff.
// shouldStealExpressionParamsToo should only be true to save expression params from being destructed (e.g. if the
// Clip is being destructed).
void Song::backUpParamManager(ModControllableAudio* modControllable, Clip* clip, ParamManagerForTimeline* paramManager,
                              bool shouldStealExpressionParamsToo) {

	if (!paramManager->containsAnyMainParamCollections()) {
		return;
	}

	modControllable->bindPresetValues(paramManager);

	uint32_t keyWords[2];
	keyWords[0] = (uint32_t)modControllable;
	keyWords[1] = (uint32_t)clip;

	int32_t indexToInsertAt;

	int32_t i = backedUpParamManagers.searchMultiWordExact(keyWords, &indexToInsertAt);

	BackedUpParamManager* element;

	// If one already existed...
	if (i != -1) {
		element = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(i);

		// Let's destroy it...
		element->paramManager.destructAndForgetParamCollections();

		// ...and replace it
doStealing:
		element->paramManager.stealParamCollectionsFrom(paramManager, shouldStealExpressionParamsToo);
	}

	// Otherwise, insert one
	else {
		i = indexToInsertAt;
		Error error = backedUpParamManagers.insertAtIndex(i);

		// If RAM error...
		if (error != Error::NONE) {

			// Destroy paramManager
			paramManager->destructAndForgetParamCollections();
		}

		// Or if that went fine...
		else {
			element = new (backedUpParamManagers.getElementAddress(i)) BackedUpParamManager();

			element->modControllable = modControllable;
			element->clip = clip;
			goto doStealing;
		}
	}
}

void Song::deleteBackedUpParamManagersForClip(Clip* clip) {

	AudioEngine::logAction("Song::deleteBackedUpParamManagersForClip");

	// Ok, this is the one sticky one where we actually do have to go through every element
	int32_t i = 0;

	while (i < backedUpParamManagers.getNumElements()) {

		BackedUpParamManager* backedUp = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(i);
		if (backedUp->clip == clip) {

			AudioEngine::routineWithClusterLoading();

			// We ideally want to just set the Clip to NULL. We can just do this if the previous element didn't have
			// the same ModControllable
			if (i == 0
			    || ((BackedUpParamManager*)backedUpParamManagers.getElementAddress(i - 1))->modControllable
			           != backedUp->modControllable) {
				backedUp->clip = nullptr;
				i++;
			}

			// Othwerwise...
			else {

				ParamManagerForTimeline paramManager;
				paramManager.stealParamCollectionsFrom(&backedUp->paramManager, false);
				ModControllableAudio* modControllable = backedUp->modControllable;

				// Destruct backed up param manager in case it also had expression params
				backedUp->~BackedUpParamManager();
				backedUpParamManagers.deleteAtIndex(i);

				// ...and then go find the first one that had this ModControllable
				int32_t j = backedUpParamManagers.search((uint32_t)modControllable, GREATER_OR_EQUAL, 0,
				                                         i); // Search by first word only
				BackedUpParamManager* firstElementWithModControllable =
				    (BackedUpParamManager*)backedUpParamManagers.getElementAddress(j);

				// If it already had a NULL Clip, we have to replace its ParamManager
				if (!firstElementWithModControllable->clip) {
					firstElementWithModControllable->paramManager.destructAndForgetParamCollections();

					firstElementWithModControllable->paramManager.stealParamCollectionsFrom(&paramManager);

					// Don't increment i, as we've deleted an element instead
				}

				// Otherwise, we insert before it
				else {
					Error error = backedUpParamManagers.insertAtIndex(j);

					// If RAM error (surely would never happen since we just deleted an element)...
					if (error != Error::NONE) {
						// Don't increment i, as we've deleted an element instead
					}

					// Or if that went fine...
					else {
						BackedUpParamManager* newElement =
						    new (backedUpParamManagers.getElementAddress(j)) BackedUpParamManager();

						newElement->modControllable = modControllable;
						newElement->clip = nullptr;
						newElement->paramManager.stealParamCollectionsFrom(&paramManager);
						i++; // We deleted an element, but inserted one too
					}
				}
			}
		}
		else {
			i++;
		}
	}

	// Test that everything's still in order

#if ALPHA_OR_BETA_VERSION
	AudioEngine::routineWithClusterLoading();

	Clip* lastClip;
	ModControllableAudio* lastModControllable;

	for (int32_t i = 0; i < backedUpParamManagers.getNumElements(); i++) {

		BackedUpParamManager* backedUp = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(i);

		if (i >= 1) {

			if (backedUp->modControllable < lastModControllable) {
				FREEZE_WITH_ERROR("E053");
			}

			else if (backedUp->modControllable == lastModControllable) {
				if (backedUp->clip < lastClip) {
					FREEZE_WITH_ERROR("E054");
				}
				else if (backedUp->clip == lastClip) {
					FREEZE_WITH_ERROR("E055");
				}
			}
		}

		lastClip = backedUp->clip;
		lastModControllable = backedUp->modControllable;
	}

#endif
}

void Song::deleteBackedUpParamManagersForModControllable(ModControllableAudio* modControllable) {

	int32_t iAnyClip =
	    backedUpParamManagers.search((uint32_t)modControllable, GREATER_OR_EQUAL); // Search by first word only

	while (true) {
		if (iAnyClip >= backedUpParamManagers.getNumElements()) {
			return;
		}
		BackedUpParamManager* elementAnyClip = (BackedUpParamManager*)backedUpParamManagers.getElementAddress(iAnyClip);
		if (elementAnyClip->modControllable != modControllable) {
			return;
		}

		// Destruct paramManager
		elementAnyClip->~BackedUpParamManager();

		// Delete from Vector
		backedUpParamManagers.deleteAtIndex(iAnyClip);
	}
}

#if ALPHA_OR_BETA_VERSION
namespace {
// Whether any of a manager's parameters is bound to one of an owner's baselines.
PLACE_SDRAM_TEXT bool boundToBaselinesOf(ParamManager& manager, const ModControllableAudio& owner) {
	for (auto* summary = manager.summaries; summary->paramCollection != nullptr; ++summary) {
		auto* collection = summary->paramCollection;
		auto kind = collection->getParamKind();
		if (kind == params::Kind::PATCHED || kind == params::Kind::UNPATCHED_SOUND
		    || kind == params::Kind::UNPATCHED_GLOBAL) {
			auto* set = static_cast<ParamSet*>(collection);
			for (int32_t p = 0; p < set->getNumParams(); ++p) {
				ClipParamValue* value = set->getClipValueStorage(p);
				if (value != nullptr && owner.holdsPreset(value->getPresetBinding())) {
					return true;
				}
			}
		}
		else if (kind == params::Kind::PATCH_CABLE) {
			auto* cables = static_cast<PatchCableSet*>(collection);
			for (int32_t c = 0; c < cables->numPatchCables; ++c) {
				if (owner.holdsPreset(cables->patchCables[c].clipValue.getPresetBinding())) {
					return true;
				}
			}
		}
	}
	return false;
}
} // namespace
#endif

PLACE_SDRAM_TEXT void Song::checkNothingBoundToBaselinesOf([[maybe_unused]] ModControllableAudio* owner,
                                                           [[maybe_unused]] Output* output) {
#if ALPHA_OR_BETA_VERSION
	auto check = [&](ParamManager& manager) {
		if (boundToBaselinesOf(manager, *owner)) {
			FREEZE_WITH_ERROR("E470");
		}
	};
	for (int32_t i = 0; i < backedUpParamManagers.getNumElements(); ++i) {
		check(static_cast<BackedUpParamManager*>(backedUpParamManagers.getElementAddress(i))->paramManager);
	}
	for (Clip* clip : AllClips::everywhere(this)) {
		if (clip->output != output) {
			continue;
		}
		check(clip->paramManager);
		if (clip->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			check(instrument_clip->backedUpParamManagerMIDI);
			for (int32_t r = 0; r < instrument_clip->noteRows.getNumElements(); ++r) {
				check(instrument_clip->noteRows.getElement(r)->paramManager);
			}
		}
	}
#endif
}

PLACE_SDRAM_TEXT void Song::checkNothingBoundToBaselinesOf([[maybe_unused]] Output* output) {
#if ALPHA_OR_BETA_VERSION
	// Only these outputs' owners, and a kit's sound drums, hold baselines (ModControllableAudio).
	if (output->type != OutputType::SYNTH && output->type != OutputType::KIT && output->type != OutputType::AUDIO) {
		return;
	}
	checkNothingBoundToBaselinesOf(static_cast<ModControllableAudio*>(output->toModControllable()), output);
	if (output->type == OutputType::KIT) {
		for (Drum* drum = static_cast<Kit*>(output)->firstDrum; drum != nullptr; drum = drum->next) {
			if (drum->type == DrumType::SOUND) {
				checkNothingBoundToBaselinesOf(static_cast<SoundDrum*>(drum), output);
			}
		}
	}
#endif
}

// TODO: should we also check whether any arranger clips active and playing in session mode? For next function
// too...
bool Song::doesOutputHaveActiveClipInSession(Output* output) {

	for (Clip* clip : AllClips::inSession(this)) {
		if (isClipActive(clip) && clip->output == output) {
			return true;
		}
	}

	return false;
}

// This is for non-audio Instruments only, so no name is relevant
bool Song::doesNonAudioSlotHaveActiveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot) {

	// For each Clip in session
	for (Clip* clip : AllClips::inSession(this)) {

		if (isClipActive(clip) && clip->type == ClipType::INSTRUMENT) {

			Instrument* instrument = (Instrument*)clip->output;

			if (instrument->type == outputType && ((NonAudioInstrument*)instrument)->getChannel() == slot
			    && (outputType == OutputType::CV || ((MIDIInstrument*)instrument)->channelSuffix == subSlot)) {
				return true;
			}
		}
	}

	return false;
}

// This is for non-audio Instruments only, so no name is relevant
bool Song::doesNonAudioSlotHaveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot) {

	// For each Clip in session
	for (Clip* clip : AllClips::inSession(this)) {

		if (clip->type == ClipType::INSTRUMENT) {

			Instrument* instrument = (Instrument*)clip->output;

			if (instrument->type == outputType && ((NonAudioInstrument*)instrument)->getChannel() == slot
			    && (outputType == OutputType::CV || ((MIDIInstrument*)instrument)->channelSuffix == subSlot)) {
				return true;
			}
		}
	}

	return false;
}

bool Song::doesOutputHaveAnyClips(Output* output) {
	// Check arranger ones first via clipInstances
	// TODO: why is this better than arrangerOnlyClips? Is this just a performance
	// consideration?
	for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
		ClipInstance* thisInstance = output->clipInstances.getElement(i);
		if (thisInstance->clip) {
			return true;
		}
	}

	// Then session ones
	for (Clip* clip : AllClips::inSession(this)) {
		if (clip->output == output) {
			return true;
		}
	}

	return false;
}

void Song::restoreClipStatesBeforeArrangementPlay() {

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		clip->activeIfNoSolo = clip->wasActiveBefore;
		clip->soloingInSessionMode = false;
	}

	anyClipsSoloing = false;

	// Do not set the Instruments' activeClips. We want them to stay as they were when the song ended
}

// Returns fallbackSection if they're all full; existing callers default to section zero.
int32_t Song::getLowestSectionWithNoSessionClipForOutput(Output* output, int32_t fallbackSection) {
	bool* sectionRepresented = (bool*)shortStringBuffer;
	memset(sectionRepresented, 0, kMaxNumSections);

	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);
		if (clip->output == output && clip->section < kMaxNumSections) {
			sectionRepresented[clip->section] = true;
		}
	}

	for (int32_t s = 0; s < kMaxNumSections; s++) {
		if (!sectionRepresented[s]) {
			return s;
		}
	}

	return fallbackSection;
}

void Song::assertActiveness(ModelStackWithTimelineCounter* modelStack, int32_t endInstanceAtTime) {

	Clip* theActiveClip = (Clip*)modelStack->getTimelineCounter();

	bool anyClipStoppedSoloing = false;

	Output* output = theActiveClip->output;

	// Stop any Clips with same Output
	// For each Clip in session and arranger for specific Output
	int32_t numElements = sessionClips.getNumElements();
	bool doingArrangementClips = false;
	// TODO: Should use AllClips(), but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = sessionClips.getClipAtIndex(c);
			if (clip->output != output) {
				continue;
			}
		}
		else {
			ClipInstance* clipInstance = output->clipInstances.getElement(c);
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		if (clip != theActiveClip && isClipActive(clip)) {

			if (playbackHandler.isEitherClockActive() && currentSong == this) {
				clip->expectNoFurtherTicks(this, true);
				if (playbackHandler.recording == RecordingMode::ARRANGEMENT && endInstanceAtTime != -1) {
					clip->getClipToRecordTo()->endInstance(endInstanceAtTime);
				}
			}

			if (clip->soloingInSessionMode) {
				clip->soloingInSessionMode = false;
				anyClipStoppedSoloing = true;
			}
			else {
				clip->activeIfNoSolo = false;
			}
		}
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = output->clipInstances.getNumElements();
		goto traverseClips;
	}

	if (anyClipStoppedSoloing) {
		reassessWhetherAnyClipsSoloing();
	}
	output->setActiveClip(modelStack);
}

bool Song::isClipActive(Clip const* clip) const {
	return clip->soloingInSessionMode || (clip->activeIfNoSolo && !getAnyClipsSoloing());
}

void Song::sendAllMIDIPGMs() {
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->sendMIDIPGM();
	}
}

// This is only called right after Song loaded, so we can assume all Instruments have a NULL activeClip
// It's not possible for this to stop there from being more than zero soloing Clips
void Song::sortOutWhichClipsAreActiveWithoutSendingPGMs(ModelStack* modelStack,
                                                        int32_t playbackWillStartInArrangerAtPos) {

	AudioEngine::logAction("aaa5.11");

	// If beginning playback in arranger, that's where we figure out which Clips are active - on their Outputs, and
	// generally
	if (playbackWillStartInArrangerAtPos != -1) {
		anyClipsSoloing = false;

		// We still want as many Outputs as possible to have activeClips, even if those Clips are not "active".
		// First, try arranger-only Clips.
		for (Output* output = firstOutput; output; output = output->next) {

			// Don't do any additional searching of session Clips, cos it'd be really inefficient searching all
			// session Clips for each Output
			output->pickAnActiveClipForArrangementPos(modelStack, playbackWillStartInArrangerAtPos,
			                                          PgmChangeSend::NEVER);
		}
	}

	// If not about to start playback in arranger, we give the active session Clips first dibs on being active on
	// their Output
	else {

		int32_t count = 0;

		for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
			Clip* clip = sessionClips.getClipAtIndex(c);

			if (!(count & 3)) {
				AudioEngine::routineWithClusterLoading();
				AudioEngine::logAction("aaa5.114");
			}
			count++;

			// If Clip is supposedly active...
			if (isClipActive(clip)) {

				// If the Instrument already had a Clip, we gotta be inactive...
				if (clip->output->getActiveClip()) {
					if (getAnyClipsSoloing()) {
						clip->soloingInSessionMode = false;
					}
					else {
						clip->activeIfNoSolo = false;
					}
				}

				// Otherwise, it's ours
				else {
					clip->output->setActiveClip(modelStack->addTimelineCounter(clip), PgmChangeSend::NEVER);
				}
			}
		}

		AudioEngine::logAction("aaa5.115");

		// We still want as many Outputs as possible to have activeClips, even if those Clips are not "active".
		// First, try arranger-only Clips
		for (Output* output = firstOutput; output; output = output->next) {

			// Don't do any additional searching of session Clips, cos it'd be really inefficient searching all
			// session Clips for each Instrument
			output->pickAnActiveClipIfPossible(modelStack, false, PgmChangeSend::NEVER, false);
		}
	}
	AudioEngine::logAction("aaa5.12");

	int32_t count = 0;

	// And finally, go through session Clips again, giving any more to Instruments that can be given
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);
		if (!(count & 7)) {
			AudioEngine::routineWithClusterLoading();
			AudioEngine::logAction("aaa5.125");
		}
		count++;

		// And if beginning arranger playback, some additional setting up to do at the same time
		if (playbackWillStartInArrangerAtPos != -1) {
			clip->wasActiveBefore = clip->activeIfNoSolo;
			clip->soloingInSessionMode = false;
			if (!clip->output->getActiveClip()) {
				clip->activeIfNoSolo = false;
			}
		}

		if (!clip->output->getActiveClip()) {
			clip->output->setActiveClip(modelStack->addTimelineCounter(clip), PgmChangeSend::NEVER);
		}
	}

	AudioEngine::logAction("aaa5.13");

	// Now, we want to ensure (in case of bad song file data) that any Output that doesn't have an activeClip (aka
	// doesn't have ANY Clip) definitely does have a backedUpParamManager. Only for audio Instruments
	for (Output* output = firstOutput; output;) {

		Output* nextOutput = output->next;

		// Also while we're at it, for SoundInstruments (Synths), get them to grab a copy of the arp settings
		if (output->getActiveClip()) {
			if (output->type == OutputType::SYNTH) {
				((SoundInstrument*)output)
				    ->defaultArpSettings.cloneFrom(&((InstrumentClip*)output->getActiveClip())->arpSettings);
			}
			else if (output->type == OutputType::KIT) {
				((Kit*)output)->defaultArpSettings.cloneFrom(&((InstrumentClip*)output->getActiveClip())->arpSettings);
			}
		}

		// Ok, back to the main task - if there's no activeClip...
		else {
			if (output->type == OutputType::SYNTH || output->type == OutputType::KIT) {
				if (!getBackedUpParamManagerPreferablyWithClip((ModControllableAudio*)output->toModControllable(),
				                                               nullptr)) {
#if ALPHA_OR_BETA_VERSION
					display->displayPopup("E044");
#endif
					deleteOutputThatIsInMainList(output,
					                             false); // Do *not* try to stop any auditioning first. There is
					                                     // none, and doing so would/did cause an E170.
					goto getOut;
				}
			}

			output->setupWithoutActiveClip(modelStack);
		}

#if ALPHA_OR_BETA_VERSION
		// For Kits, ensure that every audio Drum has a ParamManager somewhere
		if (output->type == OutputType::KIT) {
			Kit* kit = (Kit*)output;
			for (Drum* thisDrum = kit->firstDrum; thisDrum; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					SoundDrum* soundDrum = (SoundDrum*)thisDrum;
					if (!getBackedUpParamManagerPreferablyWithClip(soundDrum,
					                                               NULL)) { // If no backedUpParamManager...
						if (!findParamManagerForDrum(kit,
						                             soundDrum)) { // If no ParamManager with a NoteRow somewhere...
							FREEZE_WITH_ERROR("E102");
						}
					}
				}
			}
		}
#endif

getOut:
		output = nextOutput;
	}

	AudioEngine::logAction("aaa5.14");
}

// Can assume that no soloing when this is called, i.e. any Clips in here which say they're active actually are
void Song::deactivateAnyArrangementOnlyClips() {
	for (Clip* clip : AllClips::inArrangementOnly(this)) {
		if (clip->activeIfNoSolo) {
			clip->expectNoFurtherTicks(this);
			clip->activeIfNoSolo = false;
		}
	}
}

Clip* Song::getLongestClip(bool includeInactive, bool includeArrangementOnly) {
	Clip* longestClip = nullptr;

	// TODO: What about "includeArrangementOnly" ??? It was unused before the loop got changed
	// to use AllClips::everywhere(this), but uh-huh.

	// For each Clip in session and arranger
	for (Clip* clip : AllClips::everywhere(this)) {

		if (includeInactive || isClipActive(clip)) {
			if (!longestClip || clip->loopLength > longestClip->loopLength) {
				longestClip = clip;
			}
		}
	}

	return longestClip;
}

// If no such Clip exists, removes the multiple-or-factor criteria
// Includes arrangement-only Clips, which might still be playing
Clip* Song::getLongestActiveClipWithMultipleOrFactorLength(int32_t targetLength, bool revertToAnyActiveClipIfNone,
                                                           Clip* excludeClip) {
	Clip* foundClip = nullptr;
	bool foundClipIsFitting = false;
	int32_t foundClipLength;

	// For each Clip in session and arranger
	for (Clip* clip : AllClips::everywhere(this)) {

		if (clip != excludeClip && isClipActive(clip) && clip->launchStyle != LaunchStyle::FILL) {
			int32_t clipLength = clip->loopLength;
			if (clipLength == targetLength
			    || (clipLength > targetLength && ((uint32_t)clipLength % (uint32_t)targetLength) == 0)
			    || (targetLength > clipLength && ((uint32_t)targetLength % (uint32_t)clipLength) == 0)) {
				if (!foundClipIsFitting || !foundClip || clipLength > foundClipLength) {
					foundClip = clip;
					foundClipIsFitting = true;
					foundClipLength = clipLength;
				}
			}
			else {
				if (revertToAnyActiveClipIfNone && !foundClipIsFitting) {
					foundClip = clip;
				}
			}
		}
	}

	return foundClip;
}

bool Song::isOutputActiveInArrangement(Output* output) {
	return (output->soloingInArrangementMode
	        || (!getAnyOutputsSoloingInArrangement() && !output->mutedInArrangementMode));
}

void Song::setHibernatingMIDIInstrument(MIDIInstrument* newInstrument) {
	deleteHibernatingMIDIInstrument();

	hibernatingMIDIInstrument = newInstrument;
}

void Song::deleteHibernatingMIDIInstrument() {
	if (hibernatingMIDIInstrument) {
		void* toDealloc = dynamic_cast<void*>(hibernatingMIDIInstrument);
		hibernatingMIDIInstrument->~MIDIInstrument();
		delugeDealloc(toDealloc);
		hibernatingMIDIInstrument = nullptr;
	}
}

MIDIInstrument* Song::grabHibernatingMIDIInstrument(int32_t channel, int32_t channelSuffix) {
	MIDIInstrument* toReturn = hibernatingMIDIInstrument;
	hibernatingMIDIInstrument = nullptr;
	if (toReturn) {
		toReturn->setActiveClip(nullptr, PgmChangeSend::NEVER); // Not really necessary?
		toReturn->inValidState = false;

		toReturn->setChannel(channel);
		toReturn->channelSuffix = channelSuffix;
	}
	return toReturn;
}

void Song::stopAllMIDIAndGateNotesPlaying() {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (isClipActive(instrumentClip) && instrumentClip->output->type != OutputType::SYNTH) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    modelStack->addTimelineCounter(instrumentClip);
			instrumentClip->stopAllNotesPlaying(modelStackWithTimelineCounter);
		}
	}
}

void Song::stopAllAuditioning() {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (Output* output = firstOutput; output; output = output->next) {
		output->stopAnyAuditioning(modelStack);
	}
}

void Song::ensureAllInstrumentsHaveAClipOrBackedUpParamManager(char const* errorMessageNormal,
                                                               char const* errorMessageHibernating) {

#if ALPHA_OR_BETA_VERSION

	// Non-hibernating Instruments
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->type != OutputType::SYNTH && thisOutput->type != OutputType::KIT) {
			continue;
		}

		AudioEngine::routineWithClusterLoading();

		// If has Clip, that's fine
		if (getClipWithOutput(thisOutput)) {}

		else {
			if (!getBackedUpParamManagerPreferablyWithClip((ModControllableAudio*)thisOutput->toModControllable(),
			                                               nullptr)) {
				FREEZE_WITH_ERROR(errorMessageNormal);
			}
		}
	}

	// And hibernating Instruments
	for (Instrument* thisInstrument = firstHibernatingInstrument; thisInstrument;
	     thisInstrument = (Instrument*)thisInstrument->next) {
		if (thisInstrument->type != OutputType::SYNTH && thisInstrument->type != OutputType::KIT) {
			continue;
		}

		AudioEngine::routineWithClusterLoading();

		// If has Clip, it shouldn't!
		if (getClipWithOutput(thisInstrument)) {
			// gtridr got, V4.0.0-beta2. Before I fixed memory corruption issues, so hopefully could just be that.
			FREEZE_WITH_ERROR("E056");
		}

		else {
			if (!getBackedUpParamManagerPreferablyWithClip((ModControllableAudio*)thisInstrument->toModControllable(),
			                                               nullptr)) {
				FREEZE_WITH_ERROR(errorMessageHibernating);
			}
		}
	}
#endif
}

Error Song::placeFirstInstancesOfActiveClips(int32_t pos) {

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (isClipActive(clip)) {
			int32_t clipInstanceI = clip->output->clipInstances.getNumElements();
			Error error = clip->output->clipInstances.insertAtIndex(clipInstanceI);
			if (error != Error::NONE) {
				return error;
			}

			ClipInstance* clipInstance = clip->output->clipInstances.getElement(clipInstanceI);
			clipInstance->clip = clip;
			clipInstance->length = clip->loopLength;
			clipInstance->pos = pos;
		}
	}

	return Error::NONE;
}

// Normally we leave detachClipsToo as false, becuase we need to keep them attached because
// resumeClipsClonedForArrangementRecording() is about to be called, and needs them attached, and will detach them
// itself
void Song::endInstancesOfActiveClips(int32_t pos, bool detachClipsToo) {

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (isClipActive(clip)) {

			Clip* clipNow = clip->getClipToRecordTo();

			if (detachClipsToo) {
				clipNow->beingRecordedFromClip = nullptr;
			}

			int32_t clipInstanceI = clip->output->clipInstances.search(pos + 1, LESS);
			if (clipInstanceI >= 0) {
				ClipInstance* clipInstance = clip->output->clipInstances.getElement(clipInstanceI);
				if (clipInstance->clip == clipNow) {
					int32_t newLength = pos - clipInstance->pos;
					if (newLength == 0) {
						clip->output->clipInstances.deleteAtIndex(clipInstanceI);
					}
					else {
						clipInstance->length = newLength;
					}
				}
			}
		}
	}
}

void Song::resumeClipsClonedForArrangementRecording() {

	char modelStackMemoryClone[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStackClone = setupModelStackWithSong(modelStackMemoryClone, this);

	char modelStackMemoryOriginal[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStackOriginal = setupModelStackWithSong(modelStackMemoryOriginal, this);

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* originalClip = sessionClips.getClipAtIndex(c);

		Clip* clonedClip = originalClip->output->getActiveClip();
		if (clonedClip && clonedClip->beingRecordedFromClip == originalClip) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounterClone =
			    modelStackClone->addTimelineCounter(clonedClip);
			ModelStackWithTimelineCounter* modelStackWithTimelineCounterOriginal =
			    modelStackOriginal->addTimelineCounter(originalClip);
			clonedClip->resumeOriginalClipFromThisClone(modelStackWithTimelineCounterOriginal,
			                                            modelStackWithTimelineCounterClone);
		}
	}
}

void Song::clearArrangementBeyondPos(int32_t pos, Action* action) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStack = setupModelStackWithSongAsTimelineCounter(modelStackMemory);
	paramManager.trimToLength(pos, modelStack, action, false);

	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		int32_t i = thisOutput->clipInstances.search(pos, GREATER_OR_EQUAL);

		// We go through deleting the ClipInstances one by one. This is actually quite inefficient, but complicated
		// to improve on because the deletion of the Clips themselves, where there are arrangement-only ones, causes
		// the calling of output->pickAnActiveClipIfPossible. So we have to ensure that extra ClipInstances don't
		// exist at any instant in time, or else it'll look at those to pick the new activeClip, which might not
		// exist anymore.
		for (int32_t j = thisOutput->clipInstances.getNumElements() - 1; j >= i; j--) {
			ClipInstance* clipInstance = thisOutput->clipInstances.getElement(j);
			if (action) {
				action->recordClipInstanceExistenceChange(thisOutput, clipInstance, ExistenceChangeType::DELETE);
			}
			Clip* clip = clipInstance->clip;
			thisOutput->clipInstances.deleteAtIndex(j);

			deletingClipInstanceForClip(thisOutput, clip, action,
			                            true); // Could be bad that this calls the audio routine before we've
			                                   // actually deleted the ClipInstances...
		}

		// Shorten the previous one if need be
		int32_t numElements = thisOutput->clipInstances.getNumElements();
		if (numElements) {
			ClipInstance* clipInstance = thisOutput->clipInstances.getElement(numElements - 1);
			int32_t maxLength = pos - clipInstance->pos;
			if (clipInstance->length > maxLength) {
				clipInstance->change(action, thisOutput, clipInstance->pos, maxLength, clipInstance->clip);
			}
		}
	}
}

// Will call audio routine!!
// Note: in most cases (when action supplied), will try to pick a new activeClip even if told not to. But this
// should be ok
void Song::deletingClipInstanceForClip(Output* output, Clip* clip, Action* action, bool shouldPickNewActiveClip) {

	// If clipInstance had a Clip, and it's a (white) arrangement-only Clip, then the whole Clip needs deleting.
	if (clip && clip->isArrangementOnlyClip()) {

		void* memory = nullptr;

		bool deletionDone = false;

		if (action) {
			deletionDone =
			    action->recordClipExistenceChange(this, &arrangementOnlyClips, clip, ExistenceChangeType::DELETE);
			// That call will call pickAnActiveClipIfPossible() whether we like it or not...
		}

		if (!deletionDone) { // If not enough memory to create undo-history...
			actionLogger.deleteAllLogs();
			// Delete the actual Clip.
			// Will not remove Instrument from Song. Will call audio routine! That's why we deleted the ClipInstance
			// first
			int32_t index = arrangementOnlyClips.getIndexForClip(clip);
			if (index != -1) {
				arrangementOnlyClips.deleteAtIndex(index); // Shouldn't actually ever not be found
			}
			deleteClipObject(clip, false, InstrumentRemoval::NONE);
			if (shouldPickNewActiveClip) {
				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

				output->pickAnActiveClipIfPossible(modelStack, true);
			}
		}
	}
}

bool Song::arrangementHasAnyClipInstances() {
	for (Output* thisOutput = firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->clipInstances.getNumElements()) {
			return true;
		}
	}
	return false;
}

void Song::setParamsInAutomationMode(bool newState) {

	if (paramsInAutomationMode == newState) {
		return;
	}

	paramsInAutomationMode = newState;

	UnpatchedParamSet* unpatchedParams = paramManager.getUnpatchedParamSet();

	// Song scalars live independently of automation. Leaving arrangement
	// playback reveals the current song value, including edits or a reset made
	// during playback, rather than restoring a stale snapshot.
	if (!newState) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = setupModelStackWithSongAsTimelineCounter(memory.data());
		for (int32_t p = 0; p < unpatchedParams->getNumParams(); ++p) {
			auto* param = getModelStackWithParam(stack, p);
			int32_t previous = param->autoParam->getCurrentValue();
			bool automated = param->autoParam->isAutomated();
			param->autoParam->clearAutomationOffset();
			unpatchedParams->notifyParamModifiedInSomeWay(param, previous, false, automated, automated);
		}
		// Keep an exact clock, e.g. tapped or taken from an audio clip, which already plays the song tempo.
		int32_t tempo = deluge::tempo::clockValue(paramManager.getUnpatchedValueForRender(params::UNPATCHED_TEMPO));
		if (tempo == clockTempo()) {
			intBPM = tempo;
		}
		else {
			updateBPMFromAutomation(true);
		}
	}

	view.notifyParamAutomationOccurred(&paramManager, true);
}

// returns true if the whole instrument should be replaced, and not just the instrument for the given clip
// returns false iff in clip view for a clip that does not have an instance in arranger. Or if called with no clip
// which could happen from the arranger audition pad availability will be unused in session or arranger view,
// available in session for active clips in clip view, and any for inactive clips
bool Song::shouldOldOutputBeReplaced(Clip* clip, Availability* availabilityRequirement) {
	// If Clip has an "instance" within its Output in arranger, then we can only change the entire Output to a
	// different Output If in session view, change the whole instrument
	if (!clip || clip->output->clipHasInstance(clip) || getRootUI() == &sessionView) {
		if (availabilityRequirement) {
			*availabilityRequirement = Availability::INSTRUMENT_UNUSED;
		}
		return true;
	}

	else {

		if (availabilityRequirement) {
			// If Clip is "active", just make sure we pick an Output that doesn't have a Clip "active" in session
			if (isClipActive(clip)) {
				*availabilityRequirement = Availability::INSTRUMENT_AVAILABLE_IN_SESSION;
			}

			// Or if it's not "active", we can give it any Output we like
			else {
				*availabilityRequirement = Availability::ANY;
			}
		}

		// We still may as well replace the Output so long as it doesn't have any *other* Clips
		return (getClipWithOutput(clip->output, false, clip) == nullptr);
	}
}

Output* Song::navigateThroughPresetsForInstrument(Output* output, int32_t offset, Clip* displayClip) {
	if (output->type == OutputType::AUDIO) {
		return output;
	}

	// A track routed to transpose stays there until transpose is turned off in its clip's Actions menu (#5356)
	if (output->type == OutputType::MIDI_OUT && ((NonAudioInstrument*)output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_TRANSPOSE));
		return output;
	}

	actionLogger.deleteAllLogs();

	Instrument* oldInstrument = (Instrument*)output;

	OutputType outputType = oldInstrument->type;

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E063", "H063");

	// If we're in MIDI or CV mode, easy - just change the channel
	if (outputType == OutputType::MIDI_OUT || outputType == OutputType::CV) {

		NonAudioInstrument* oldNonAudioInstrument = (NonAudioInstrument*)oldInstrument;

		int32_t oldChannel = oldNonAudioInstrument->getChannel();
		int32_t newChannel = oldNonAudioInstrument->getChannel();

		int32_t oldChannelSuffix, newChannelSuffix;
		if (outputType == OutputType::MIDI_OUT) {
			oldChannelSuffix = ((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix;
			newChannelSuffix = ((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix;
		}

		// CV
		if (outputType == OutputType::CV) {
			int channelToSearch = 0;
			Instrument* instrument = nullptr;
			do {
				newChannel = CVInstrument::navigateChannels(newChannel, offset);

				if (newChannel == oldChannel) {
					display->displayPopup(l10n::get(l10n::String::STRING_FOR_NO_FREE_CHANNEL_SLOTS_AVAILABLE_IN_SONG));
					return output;
				}
				if (newChannel == CVInstrumentMode::both) {
					// in this case we just need to make sure the one were not about to give up is free
					// there probably should be a gatekeeper managing the cv/gate resources but that's a lot to
					// change and this doesn't matter much
					channelToSearch = oldChannel == 0 ? 1 : 0;
				}
				else {
					channelToSearch = newChannel;
				}
				instrument =
				    currentSong->getInstrumentFromPresetSlot(outputType, channelToSearch, -1, nullptr, nullptr, false);
			} while (instrument != nullptr && instrument != oldInstrument);
		}

		// Or MIDI
		else {

			oldNonAudioInstrument->setChannel(-1); // Get it out of the way

			do {
				// Use +/-1 step regardless of encoder so channel-wrap logic stays correct.
				int32_t step = (offset > 0) ? 1 : -1;
				newChannelSuffix += step;

				// Turned left
				if (offset < 0) {
					if (newChannelSuffix < -1) {
						newChannel = (newChannel + step) & 15;
						newChannelSuffix = currentSong->getMaxMIDIChannelSuffix(newChannel);
					}
				}

				// Turned right
				else {
					if (newChannelSuffix >= 26 || newChannelSuffix > currentSong->getMaxMIDIChannelSuffix(newChannel)) {
						newChannel = (newChannel + step) & 15;
						newChannelSuffix = -1;
					}
				}

				if (newChannel == oldChannel && newChannelSuffix == oldChannelSuffix) {
					oldNonAudioInstrument->setChannel(oldChannel); // Put it back
					display->displayPopup(l10n::get(l10n::String::STRING_FOR_NO_FREE_CHANNEL_SLOTS_AVAILABLE_IN_SONG));
					return output;
				}

			} while (currentSong->getInstrumentFromPresetSlot(outputType, newChannel, newChannelSuffix, nullptr,
			                                                  nullptr, false));

			oldNonAudioInstrument->setChannel(oldChannel); // Put it back, before switching notes off etc
		}

		if (oldNonAudioInstrument->getActiveClip() && playbackHandler.isEitherClockActive()) {
			oldNonAudioInstrument->getActiveClip()->expectNoFurtherTicks(currentSong);
		}

		// Because these are just MIDI / CV instruments and we're changing them for all Clips, we can just change
		// the existing Instrument object!
		oldNonAudioInstrument->setChannel(newChannel);
		if (outputType == OutputType::MIDI_OUT) {
			((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix = newChannelSuffix;
		}

		view.displayOutputName(oldNonAudioInstrument, true, displayClip);
	}

	// Or if we're on a Kit or Synth...
	else {
		PresetNavigationResult results = loadInstrumentPresetUI.doPresetNavigation(
		    offset, oldInstrument, Availability::INSTRUMENT_UNUSED, true, displayClip);
		if (results.error == Error::NO_ERROR_BUT_GET_OUT) {
removeWorkingAnimationAndGetOut:
			if (display->haveOLED()) {
				auto oled = static_cast<deluge::hid::display::OLED*>(display);
				oled->consoleTimerEvent();
				oled->removeWorkingAnimation();
			}
			return output;
		}
		else if (results.error != Error::NONE) {
			display->displayError(results.error);
			goto removeWorkingAnimationAndGetOut;
		}

		Instrument* newInstrument = results.fileItem->instrument;
		Browser::emptyFileItems();

		currentSong->replaceInstrument(oldInstrument, newInstrument);

		oldInstrument = newInstrument;
		display->removeLoadingAnimation();
	}

	currentSong->instrumentSwapped(oldInstrument);

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E064", "H064");

	return oldInstrument;
}

void Song::instrumentSwapped(Instrument* newInstrument) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// If we're playing, in this arrangement mode... (TODO: what if it just switched on while we were loading?)
	if (arrangement.hasPlaybackActive()) {
		int32_t i = newInstrument->clipInstances.search(arrangement.getLivePos() + 1, LESS);

tryAgain:
		if (i >= 0) {

			ClipInstance* clipInstance = newInstrument->clipInstances.getElement(i);

			// If it didn't have an actual Clip, look further back in time
			if (!clipInstance->clip) {
				i--;
				goto tryAgain;
			}

			// Ok, we've got one with a Clip.

			// If it's still playing...
			if (clipInstance->pos + clipInstance->length > playbackHandler.getActualSwungTickCount()) {
				arrangement.resumeClipInstancePlayback(clipInstance); // Sets activeClip
			}

			// Otherwise, just set the activeClip anyway
			else {
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
				    modelStack->addTimelineCounter(clipInstance->clip);
				newInstrument->setActiveClip(modelStackWithTimelineCounter);
			}
		}
	}

	// Or if not, is there another Clip which is active, which needs sorting out with the newInstrument?
	else {
		Clip* thisClip = getClipWithOutput(newInstrument, true);
		if (thisClip) {

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(thisClip);

			// Assert that thisClip is the active Clip with this Instrument - make any other Clips inactive
			// (activity status could have changed while we were loading...)
			assertActiveness(modelStackWithTimelineCounter);

			if (playbackHandler.isEitherClockActive()) {

				thisClip->setPosForParamManagers(modelStackWithTimelineCounter);
			}
		}
	}

	// If all else failed, just try to get any activeClip possible
	newInstrument->pickAnActiveClipIfPossible(modelStack);
}

Instrument* Song::changeOutputType(Instrument* oldInstrument, OutputType newOutputType) {

	int16_t newSlot = 0;
	int8_t newSubSlot = -1;

	int32_t oldSlot = newSlot;

	Instrument* newInstrument = nullptr;

	// MIDI / CV
	if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {

		int32_t numChannels = (newOutputType == OutputType::MIDI_OUT) ? 16 : kNumCVInstrumentChannels;

		while (true) {

			if (!getInstrumentFromPresetSlot(newOutputType, newSlot, newSubSlot, nullptr, nullptr, false)) {
				break;
			}

			newSlot = (newSlot + 1) % numChannels;
			newSubSlot = -1;

			// If we've searched all channels...
			if (newSlot == oldSlot) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AVAILABLE_CHANNELS));
				return nullptr;
			}
		}

		if (newOutputType == OutputType::MIDI_OUT) {
			newInstrument = grabHibernatingMIDIInstrument(newSlot, newSubSlot);
			if (newInstrument) {
				goto gotAnInstrument;
			}
		}
		newInstrument = StorageManager::createNewNonAudioInstrument(newOutputType, newSlot, newSubSlot);
		if (!newInstrument) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return nullptr;
		}

gotAnInstrument: {}
	}

	// Synth or Kit
	else {
		Error error = Browser::currentDir.set(getInstrumentFolder(newOutputType));
		if (error != Error::NONE) {
			display->displayError(error);
			return nullptr;
		}

		FileItem* fileItem = D_TRY_CATCH(loadInstrumentPresetUI.findAnUnlaunchedPresetIncludingWithinSubfolders(
		                                     this, newOutputType, Availability::INSTRUMENT_UNUSED),
		                                 error, {
			                                 display->displayError(error);
			                                 return nullptr;
		                                 });

		newInstrument = fileItem->instrument;
		bool isHibernating = newInstrument && !fileItem->instrumentAlreadyInSong;

		if (!newInstrument) {
			String newPresetName;
			fileItem->getFilenameWithoutExtension(&newPresetName);
			error =
			    StorageManager::loadInstrumentFromFile(this, nullptr, newOutputType, false, &newInstrument,
			                                           &fileItem->filePointer, &newPresetName, &Browser::currentDir);
		}

		Browser::emptyFileItems();

		if (error != Error::NONE) {
			display->displayError(error);
			return nullptr;
		}

		if (isHibernating) {
			removeInstrumentFromHibernationList(newInstrument);
		}

		display->displayLoadingAnimationText("Loading");

		newInstrument->loadAllAudioFiles(true);

		display->removeWorkingAnimation();
	}

	replaceInstrument(oldInstrument, newInstrument);
	if (display->have7SEG()) {
		view.displayOutputName(newInstrument);
	}

	instrumentSwapped(newInstrument);

	return newInstrument;
}

void Song::setupClipIndexesForSaving() {
	// For each Clip in session and arranger
	ClipArray* clipArray = &sessionClips;
	int32_t sessionIndex = 0;
	for (Clip* clip : AllClips::inSession(this)) {
		clip->indexForSaving = sessionIndex++;
	}
	// An arrangement-only Clip with no instance isn't written, so it mustn't take an index, or the Clips written after
	// it would be referred to by their instances with an index one too high when the song is read.
	int32_t arrangerOnlyIndex = 0;
	for (Clip* clip : AllClips::inArrangementOnly(this)) {
		clip->indexForSaving = clip->output->clipHasInstance(clip) ? arrangerOnlyIndex++ : Clip::kNotSaved;
	}
}

AudioOutput* Song::getFirstAudioOutput() {
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			return (AudioOutput*)output;
		}
	}
	return nullptr;
}

AudioInputChannel defaultAudioOutputInputChannel = AudioInputChannel::UNSET;

AudioOutput* Song::createNewAudioOutput(Output* replaceOutput) {
	int32_t highestNumber = 0;

	// Find highest number existent so far
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			char const* nameChars = output->name.get();
			if (memcasecmp(nameChars, "AUDIO", 5)) {
				continue;
			}

			int32_t nameLength = strlen(nameChars);
			if (nameLength < 1) {
				continue;
			}

			if (!memIsNumericChars(&nameChars[5], nameLength - 5)) {
				continue;
			}

			int32_t number = stringToInt(&nameChars[5]);
			if (number > highestNumber) {
				highestNumber = number;
			}
		}
	}

	String newName;
	Error error = newName.set("AUDIO");
	if (error != Error::NONE) {
		return nullptr;
	}

	error = newName.concatenateInt(highestNumber + 1);
	if (error != Error::NONE) {
		return nullptr;
	}

	ParamManagerForTimeline newParamManager;
	error = newParamManager.setupUnpatched();
	if (error != Error::NONE) {
		return nullptr;
	}

	void* outputMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(AudioOutput));
	if (!outputMemory) {
		return nullptr;
	}

	auto* newOutput = new (outputMemory) AudioOutput();
	newOutput->name.set(&newName);

	// Set input channel to previously used one. If none selected, see what's in Song
	if (defaultAudioOutputInputChannel == AudioInputChannel::UNSET) {

		defaultAudioOutputInputChannel = AudioInputChannel::LEFT;
		for (Output* output = firstOutput; output; output = output->next) {
			if (output->type == OutputType::AUDIO) {
				defaultAudioOutputInputChannel = ((AudioOutput*)output)->inputChannel;
				break;
			}
		}
	}

	newOutput->inputChannel = defaultAudioOutputInputChannel;

	GlobalEffectableForClip::initParamsForAudioClip(&newParamManager);

	backUpParamManager((ModControllableAudio*)newOutput->toModControllable(), nullptr, &newParamManager, true);

	if (replaceOutput) {
		replaceOutputLowLevel(newOutput, replaceOutput);
	}

	else {
		addOutput(newOutput);
	}
	return newOutput;
}

Output* Song::getNextAudioOutput(int32_t offset, Output* oldOutput, Availability availabilityRequirement) {

	Output* newOutput = oldOutput;

	// Forward
	if (offset < 0) { // Reverses direction
		while (true) {
			newOutput = newOutput->next;
			if (!newOutput) {
				newOutput = firstOutput;
			}
			if (newOutput == oldOutput) {
				break;
			}
			if (availabilityRequirement >= Availability::INSTRUMENT_AVAILABLE_IN_SESSION
			    && doesOutputHaveActiveClipInSession(newOutput)) {
				continue;
			}
			if (newOutput->type == OutputType::AUDIO) {
				break;
			}
		}
	}

	// Backward
	else {
		Output* investigatingOutput = oldOutput;
		while (true) {
			investigatingOutput = investigatingOutput->next;
			if (!investigatingOutput) {
				investigatingOutput = firstOutput;
			}
			if (investigatingOutput == oldOutput) {
				break;
			}
			if (availabilityRequirement >= Availability::INSTRUMENT_AVAILABLE_IN_SESSION
			    && doesOutputHaveActiveClipInSession(investigatingOutput)) {
				continue;
			}
			if (investigatingOutput->type == OutputType::AUDIO) {
				newOutput = investigatingOutput;
			}
		}
	}

	return newOutput;
}

// Unassign all Voices first
void Song::replaceOutputLowLevel(Output* newOutput, Output* oldOutput) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	oldOutput->stopAnyAuditioning(modelStack);

	Output** prevPointer;
	for (prevPointer = &firstOutput; *prevPointer != oldOutput; prevPointer = &(*prevPointer)->next) {}
	newOutput->next = oldOutput->next;
	*prevPointer = newOutput;
	trackStateChanged(); // Tracks renumbered

	// Migrate all ClipInstances from oldInstrument to newInstrument
	newOutput->clipInstances.swapStateWith(&oldOutput->clipInstances);

	newOutput->colour = oldOutput->colour;
	oldOutput->colour = 0;

	newOutput->mutedInArrangementMode = oldOutput->mutedInArrangementMode;
	oldOutput->mutedInArrangementMode = false;

	newOutput->soloingInArrangementMode = oldOutput->soloingInArrangementMode;
	oldOutput->soloingInArrangementMode = false;

	newOutput->armedForRecording = oldOutput->armedForRecording;
	oldOutput->armedForRecording = false;

	newOutput->setUSBBus(oldOutput->getUSBBus());
	oldOutput->setUSBBus(0);

	newOutput->takeTrackLinkFrom(*oldOutput);

	retargetRecordingFromReferences(oldOutput, newOutput);

	// Properly do away with the oldInstrument
	deleteOrAddToHibernationListOutput(oldOutput);

	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

void Song::getNoteLengthName(StringBuf& buffer, uint32_t noteLength, char const* const notesString,
                             bool clarifyPerColumn) const {
	getNoteLengthNameFromMagnitude(buffer, getNoteMagnitudeFfromNoteLength(noteLength, getInputTickMagnitude()),
	                               notesString, clarifyPerColumn);
}

Instrument* Song::getNonAudioInstrumentToSwitchTo(OutputType newOutputType, Availability availabilityRequirement,
                                                  int16_t newSlot, int8_t newSubSlot,
                                                  bool* instrumentWasAlreadyInSong) {
	int32_t numChannels = (newOutputType == OutputType::MIDI_OUT) ? 16 : kNumCVInstrumentChannels;
	Instrument* newInstrument;
	int32_t oldSlot = newSlot;

	while (true) {

		newInstrument = getInstrumentFromPresetSlot(newOutputType, newSlot, newSubSlot, nullptr, nullptr,
		                                            false); // This will always be false! Might rework this though

		if (availabilityRequirement == Availability::ANY) {
			break;
		}
		else if (availabilityRequirement == Availability::INSTRUMENT_AVAILABLE_IN_SESSION) {
			if (!newInstrument || !getClipWithOutput(newInstrument, true)) {
				break;
			}
		}
		else if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
			if (!newInstrument) {
				break;
			}
		}

		newSlot = (newSlot + 1) % numChannels;
		newSubSlot = -1;

		// If we've searched all channels...
		if (newSlot == oldSlot) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_UNUSED_CHANNELS_AVAILABLE));
			return nullptr;
		}
	}

	*instrumentWasAlreadyInSong = (newInstrument != nullptr);

	// If that didn't work... make a new Instrument to switch to
	if (!newInstrument) {

		if (newOutputType == OutputType::MIDI_OUT) {
			newInstrument = grabHibernatingMIDIInstrument(newSlot, newSubSlot);
			if (newInstrument) {
				goto gotAnInstrument;
			}
		}
		newInstrument = StorageManager::createNewNonAudioInstrument(newOutputType, newSlot, newSubSlot);
		if (!newInstrument) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return nullptr;
		}
	}

gotAnInstrument:
	return newInstrument;
}

void Song::removeSessionClip(Clip* clip, int32_t clipIndex, bool forceClipsAboveToMoveVertically) {

	// If this is the current Clip for the ClipView...
	if (currentClip == clip) {
		currentClip = nullptr;
	}

	// Must unsolo the Clip before we delete it, in case its play-pos needs to be grabbed for another Clip
	if (clip->soloingInSessionMode) {
		session.unsoloClip(clip);
	}

	// See if any instances in arranger
	bool foundAtLeastOneInstanceInArranger = false;
	Output* output = clip->output;

	for (int32_t i = 0; i < output->clipInstances.getNumElements(); i++) {
		ClipInstance* clipInstance = output->clipInstances.getElement(i);
		if (clipInstance->clip == clip) {

			int32_t lengthGotUpTo = clipInstance->length;
			int32_t startPos = clipInstance->pos;

			bool deletedAnyElements = false;

lookAtNextOne:
			if (i + 1 < output->clipInstances.getNumElements() && (lengthGotUpTo % clip->loopLength) == 0) {

				// See if next ClipInstance has the same Clip and lines up as a repeat...
				ClipInstance* nextClipInstance =
				    output->clipInstances.getElement(i + 1); // We already checked that this exists
				if (nextClipInstance->clip == clip && startPos + lengthGotUpTo == nextClipInstance->pos) {

					lengthGotUpTo += nextClipInstance->length;

					// Delete that later ClipInstance
					arrangement.rowEdited(output, nextClipInstance->pos,
					                      nextClipInstance->pos + nextClipInstance->length, clip, nullptr);
					output->clipInstances.deleteAtIndex(i + 1);
					deletedAnyElements = true;
					goto lookAtNextOne;
				}
			}

			if (deletedAnyElements) {
				clipInstance = output->clipInstances.getElement(i); // Gotta re-get, since storage has changed
			}

			// If we'd already found one, we'll have to create a clone for this one - and possibly extend it
			if (foundAtLeastOneInstanceInArranger) {
				arrangement.doUniqueCloneOnClipInstance(clipInstance, lengthGotUpTo);
			}

			// Otherwise, just extend its length if needed
			else {
				if (deletedAnyElements) {
					int32_t oldLength = clipInstance->length;
					clipInstance->length = lengthGotUpTo;
					arrangement.rowEdited(output, startPos + oldLength, startPos + lengthGotUpTo, nullptr,
					                      clipInstance);
				}
			}

			foundAtLeastOneInstanceInArranger = true;
		}
	}

	int32_t clipYDisplay = clipIndex - songViewYScroll;
	int32_t bottomYDisplay = -songViewYScroll;
	int32_t topYDisplay = bottomYDisplay + sessionClips.getNumElements() - 1;
	bottomYDisplay = std::max(bottomYDisplay, 0_i32);
	topYDisplay = std::min(topYDisplay, kDisplayHeight - 1);
	int32_t amountOfStuffAbove = topYDisplay - clipYDisplay;
	int32_t amountOfStuffBelow = clipYDisplay - bottomYDisplay;

	removeSessionClipLowLevel(clip, clipIndex);

	// If there was at least one instance, don't properly delete the Clip - just put it in the arranger only. But do
	// stop it playing!
	if (foundAtLeastOneInstanceInArranger) {

		arrangementOnlyClips.insertClipAtIndex((InstrumentClip*)clip, 0);
		clip->detachFromSection(*this);
	}

	// Otherwise, delete as usual
	else {
		deleteClipObject(clip, false, InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
	}

	if (forceClipsAboveToMoveVertically || amountOfStuffAbove > amountOfStuffBelow) {
		songViewYScroll--;
	}

	AudioEngine::mustUpdateReverbParamsBeforeNextRender =
	    true; // Necessary? Maybe the Instrument would get deleted from the master list?
}

// Please stop the Clip from soloing before calling this
void Song::removeSessionClipLowLevel(Clip* clip, int32_t clipIndex) {

	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == &session && clip->activeIfNoSolo) {
		clip->expectNoFurtherTicks(this);
		clip->activeIfNoSolo = false;
	}

	for (int y = 0; y < 8; y++) {
		auto& m = sessionMacros[y];
		if (m.kind == CLIP_LAUNCH && m.clip == clip) {
			m.kind = NO_MACRO;
		}
	}

	sessionClips.deleteAtIndex(clipIndex);
}

// originalClipIndex is optional
bool Song::deletePendingOverdubs(Output* onlyWithOutput, int32_t* originalClipIndex,
                                 bool createConsequencesForOtherLinearlyRecordingClips) {

	// You'd kind of think that we'd want to just not bother with this if playback isn't active, but we're not
	// allowed to apply that logic, cos this will get called as playback ends, but after playbackState is set to 0

	// But, we're still allowed to do this check
	if (playbackHandler.isEitherClockActive() && currentPlaybackMode != &session) {
		return false;
	}

	bool anyDeleted = false;

	// For each Clip in session
	for (int32_t c = sessionClips.getNumElements() - 1; c >= 0; c--) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (clip->isPendingOverdub && (!onlyWithOutput || clip->output == onlyWithOutput)) {
			removeSessionClip(clip, c, true);

			if (originalClipIndex && *originalClipIndex > c) {
				(*originalClipIndex)--;
			}

			anyDeleted = true;
		}
		// this isn't actually deleting, but it is clearing a pending overdub which is what matters for the caller
		else if (clip->armState == ArmState::ON_TO_RECORD) {
			clip->armState = ArmState::OFF;
			anyDeleted = true;
		}
	}
	D_PRINTLN("Deleted pending overdubs");
	return anyDeleted;
}

int32_t Song::getYScrollSongViewWithoutPendingOverdubs() {
	int32_t numToSearch = std::min(sessionClips.getNumElements(), songViewYScroll + kDisplayHeight);

	int32_t outputValue = songViewYScroll;

	for (int32_t i = 0; i < numToSearch; i++) {
		Clip* clip = sessionClips.getClipAtIndex(i);
		if (clip->isPendingOverdub) {
			outputValue--;
		}
	}

	return outputValue;
}

Clip* Song::getPendingOverdubWithOutput(Output* output) {

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (clip->isPendingOverdub && clip->output == output) {
			return clip;
		}
	}

	return nullptr;
}

Clip* Song::getClipWithOutputAboutToBeginLinearRecording(Output* output) {

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (clip->output == output && clip->armState != ArmState::OFF && !isClipActive(clip)
		    && clip->wantsToBeginLinearRecording(this)) {
			return clip;
		}
	}

	return nullptr;
}

Clip* Song::createPendingNextOverdubBelowClip(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature) {
	Clip* newClip = clip; // we're returning the clip to be scheduled, default to this one
	// No automatic overdubs are allowed during soloing, cos that's just too complicated
	if (anyClipsSoloing) {
		display->displayPopup(
		    deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_CREATE_OVERDUB_WHILE_CLIPS_SOLOING));
		return nullptr;
	}
	int32_t takeSection = 0;
	if (isTakeOverdub(newOverdubNature)) {
		// Takes fill the lowest unused section on this output.
		// We could change the behaviour to place them after the source clip instead by searching
		// upward from clip->section + 1 for a section without a session clip on this output (optionally wrapping).
		takeSection = getLowestSectionWithNoSessionClipForOutput(clip->output, -1);
		if (takeSection < 0) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_FREE_TAKE_SECTIONS));
			return nullptr;
		}
	}
	// Takes always need a fresh clip, even on outputs that support overdubbing in place.
	if (isTakeOverdub(newOverdubNature) || clip->shouldCloneForOverdubs()) {
		if (!sessionClips.ensureEnoughSpaceAllocated(1)) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return nullptr;
		}
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		newClip = clip->cloneAsNewOverdub(modelStackWithTimelineCounter, newOverdubNature);

		if (newClip && newClip != clip) {
			newClip->overdubNature = newOverdubNature;
			if (isTakeOverdub(newOverdubNature)) {
				newClip->section = takeSection;
			}
			sessionClips.insertClipAtIndex(newClip, clipIndex);
			if (clipIndex != songViewYScroll) {
				songViewYScroll++;
			}

			// use root UI in case this is called from performance view
			sessionView.requestRendering(getRootUI());
		}
	}
	else {
		clip->setupOverdubInPlace(newOverdubNature);
	}

	return newClip;
}

bool Song::hasAnyPendingNextOverdubs() {

	// For each Clip in session
	for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
		Clip* clip = sessionClips.getClipAtIndex(c);

		if (clip->isPendingOverdub) {
			return true;
		}
	}

	return false;
}

int32_t Song::countAudioVoices() const {
	int32_t i = 0;
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			// this checks whether the audio output is skipping rendering
			// to be rendering, the audio output must have:
			// a) an active clip; and
			// b) is monitoring and/or has a voice sample assigned
			if (!output->isSkippingRendering()) {
				// A sampler or looper track can be rendering with no active clip
				AudioClip* clip = (AudioClip*)output->getActiveClip();
				// this seems to be the only way to find whether the voice is sounding
				if (clip != nullptr && isClipActive(clip)) {
					i++;
				}
			}
		}
	}
	return i;
}

void Song::cullAudioClipVoice() {
	AudioClip* bestClip = nullptr;
	uint64_t lowestImmunity = 0xFFFFFFFFFFFFFFFF;

	// find the audio clip with the lowest cull immunity
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			if (output->getActiveClip()) {
				AudioClip* clip = (AudioClip*)output->getActiveClip();
				if (clip->voiceSample && clip->voiceSample->oscPos > 0) {
					uint64_t immunity = clip->getCullImmunity();
					// is this the audio clip with the lowest cull immunity so far?
					if (immunity < lowestImmunity) {
						lowestImmunity = immunity;
						bestClip = clip;
					}
				}
			}
		}
	}

	// did we find an audio clip voice to cull?
	if (bestClip) {
		// cull the audio clip voice with the lowest immunity
		bestClip->unassignVoiceSample(false);
		D_PRINTLN("audio clip voice culled!");
	}
}

void Song::swapClips(Clip* newClip, Clip* oldClip, int32_t clipIndex) {
	sessionClips.setPointerAtIndex(newClip, clipIndex);

	if (oldClip == getSyncScalingClip()) {
		syncScalingClip = newClip;
	}

	if (oldClip == currentClip) {
		currentClip = newClip;
	}

	// A clip-launch macro bound to the old clip would otherwise keep pointing at it after it's freed below
	for (auto& m : sessionMacros) {
		if (m.kind == CLIP_LAUNCH && m.clip == oldClip) {
			m.clip = newClip;
		}
	}

	deleteClipObject(oldClip);
}

Clip* Song::replaceInstrumentClipWithAudioClip(Clip* oldClip, int32_t clipIndex) {

	// Allocate memory for audio clip
	void* clipMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(AudioClip));
	if (!clipMemory) {
		return nullptr;
	}

	// Suss output
	AudioOutput* newOutput = createNewAudioOutput();
	if (!newOutput) {
		delugeDealloc(clipMemory);
		return nullptr;
	}

	newOutput->colour = oldClip->output->colour;

	// Create the audio clip and ParamManager
	AudioClip* newClip = new (clipMemory) AudioClip();

	// Give the new clip its stuff
	newClip->cloneFrom(oldClip);
	newClip->colourOffset = random(72);
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);
	newClip->setOutput(modelStack->addTimelineCounter(newClip), newOutput);

	if (defaultAudioClipOverdubOutputCloning == -1) {
		defaultAudioClipOverdubOutputCloning = 1;
		// For each Clip in session
		for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
			Clip* clip = sessionClips.getClipAtIndex(c);

			if (clip->type == ClipType::AUDIO && clip->armedForRecording) {
				defaultAudioClipOverdubOutputCloning = ((AudioClip*)clip)->overdubsShouldCloneOutput;
				break;
			}
		}
	}
	newClip->overdubsShouldCloneOutput = defaultAudioClipOverdubOutputCloning;

	// Might want to prevent new audio clip from being active if playback is on
	if (playbackHandler.playbackState && isClipActive(oldClip)) {
		newClip->activeIfNoSolo = false;

		// Must unsolo the Clip before we delete it, in case its play-pos needs to be grabbed for another Clip
		if (oldClip->soloingInSessionMode) {
			session.unsoloClip(oldClip);
		}
	}

	swapClips(newClip, oldClip, clipIndex);

	return newClip;
}

void Song::changeSwingInterval(int32_t newValue) {

	swingInterval = newValue;

	if (playbackHandler.isInternalClockActive()) {

		int32_t leftShift = 10 - swingInterval;
		leftShift = std::max(leftShift, 0_i32);
		uint32_t doubleSwingInterval = 3 << (leftShift);

		// Rejig the timer tick stuff
		uint64_t currentInternalTick = playbackHandler.getCurrentInternalTickCount();

		uint64_t startOfSwingWindow = currentInternalTick / doubleSwingInterval * doubleSwingInterval;

		if (startOfSwingWindow != playbackHandler.lastTimerTickActioned) {
			playbackHandler.timeLastTimerTickBig = (uint64_t)playbackHandler.getInternalTickTime(startOfSwingWindow)
			                                       << 32;

			playbackHandler.lastTimerTickActioned = startOfSwingWindow;
		}

		playbackHandler.scheduleNextTimerTick(doubleSwingInterval);

		// Reschedule all the other stuff
		playbackHandler.swungTickScheduled = false;
		playbackHandler.scheduleSwungTickFromInternalClock();

		if (playbackHandler.currentlySendingMIDIOutputClocks()) {
			playbackHandler.midiClockOutTickScheduled = false;
			playbackHandler.scheduleMIDIClockOutTick();
		}

		if (cvEngine.isTriggerClockOutputEnabled()) {
			playbackHandler.triggerClockOutTickScheduled = false;
			playbackHandler.scheduleTriggerClockOutTick();
		}
	}
}

uint32_t Song::getSixteenthNoteLength() {
	return increaseMagnitude(6, getInputTickMagnitude());
}

uint32_t Song::getQuarterNoteLength() {
	return increaseMagnitude(24, getInputTickMagnitude());
}

uint32_t Song::getBarLength() {
	return increaseMagnitude(96, getInputTickMagnitude());
}

// ----- PlayPositionCounter implementation -------

bool Song::isPlayingAutomationNow() const {
	return (currentPlaybackMode == &arrangement || playbackHandler.recording == RecordingMode::ARRANGEMENT);
}

bool Song::backtrackingCouldLoopBackToEnd() const {
	return false;
}

int32_t Song::getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const {
	return 2147483647;
}

void Song::getActiveModControllable(ModelStackWithTimelineCounter* modelStack) {
	if (affectEntire) {
		modelStack->setTimelineCounter(this);
		modelStack->addOtherTwoThingsButNoNoteRow(&globalEffectable, &paramManager);
	}
	else {
		modelStack->setTimelineCounter(nullptr);
		modelStack->addOtherTwoThingsButNoNoteRow(nullptr, nullptr);
	}
}

void Song::expectEvent() {
	playbackHandler.expectEvent();
}

uint32_t Song::getLivePos() const {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return playbackHandler.getActualArrangementRecordPos();
	}
	else {
		return arrangement.getLivePos();
	}
}

// I think I created this function to be called during the actioning of a swung tick, when we know that no further
// swung ticks have passed since the last actioned one
int32_t Song::getLastProcessedPos() const {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return playbackHandler.getArrangementRecordPosAtLastActionedSwungTick();
	}
	else {
		return arrangement.lastProcessedPos;
	}
}

int32_t Song::getLoopLength() const {
	return 2147483647;
}

TimelineCounter* Song::getTimelineCounterToRecordTo() {
	return this;
}

void Song::setDefaultVelocityForAllInstruments(uint8_t newDefaultVelocity) {
	for (Output* output = firstOutput; output; output = output->next) {
		if (output->type != OutputType::AUDIO) {
			((Instrument*)output)->defaultVelocity = newDefaultVelocity;
		}
	}

	for (Instrument* instrument = firstHibernatingInstrument; instrument; instrument = (Instrument*)instrument->next) {
		instrument->defaultVelocity = newDefaultVelocity;
	}
}

int32_t Song::convertSyncLevelFromFileValueToInternalValue(int32_t fileValue) {

	// The file value is relative to insideWorldTickMagnitude etc, though if insideWorldTickMagnitude is 1 (which
	// used to be the default), it comes out as the same value anyway (kind of a side point)

	if (fileValue == 0) {
		return 0; // 0 means "off"
	}
	int32_t internalValue = fileValue + 1 - (getInputTickMagnitude());
	if (internalValue < 1) {
		internalValue = 1;
	}
	else if (internalValue > 9) {
		internalValue = 9;
	}

	return internalValue;
}

int32_t Song::convertSyncLevelFromInternalValueToFileValue(int32_t internalValue) {

	if (internalValue == 0) {
		return 0; // 0 means "off"
	}
	int32_t fileValue = internalValue - 1 + (getInputTickMagnitude());
	if (fileValue < 1) {
		fileValue = 1;
	}

	return fileValue;
}

String Song::getSongFullPath() {
	String fullPath;
	fullPath.concatenate(&dirPath);
	fullPath.concatenate("/");
	fullPath.concatenate(&name);
	fullPath.concatenate(".XML");
	return fullPath;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
void Song::setSongFullPath(const char* fullPath) {
	if (char* filename = strrchr((char*)fullPath, '/')) {
		auto fullPathLength = strlen(fullPath);
		char dir[sizeof(char) * fullPathLength + 1];

		memset(dir, 0, sizeof(char) * fullPathLength + 1);
		strncpy(dir, fullPath, fullPathLength - strlen(filename));

		dirPath.set(dir);
		name.set(++filename);
	}
	else {
		name.set(fullPath);
	}
}
#pragma GCC diagnostic pop

void Song::midiCableBendRangeUpdatedViaMessage(ModelStack* modelStack, MIDICable& cable, int32_t channelOrZone,
                                               int32_t whichBendRange, int32_t bendSemitones) {

	// Go through all Instruments...
	for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->offerBendRangeUpdate(modelStack, cable, channelOrZone, whichBendRange, bendSemitones);
	}
}

Error Song::addInstrumentsToFileItems(OutputType outputType) {
	bool doingHibernatingOnes;
	Output* thisOutput;
	if (false) {
doHibernatingInstruments:
		thisOutput = firstHibernatingInstrument;
		doingHibernatingOnes = true;
	}
	else {
		thisOutput = firstOutput;
		doingHibernatingOnes = false;
	}

	// First, check all other Instruments in memory, in case the next one in line isn't saved
	for (; thisOutput; thisOutput = thisOutput->next) {

		if (thisOutput->type != outputType) {
			continue;
		}

		Instrument* thisInstrument = (Instrument*)thisOutput;

		// If different path, it's not relevant.
		if (!thisInstrument->dirPath.equals(&Browser::currentDir)) {
			continue;
		}

		FileItem* thisItem = loadInstrumentPresetUI.getNewFileItem();

		if (!thisItem) {
			return Error::INSUFFICIENT_RAM;
		}

		Error error = thisItem->setupWithInstrument(thisInstrument, doingHibernatingOnes);

		if (error != Error::NONE) {
			return error;
		}
	}

	if (!doingHibernatingOnes) {
		goto doHibernatingInstruments;
	}

	return Error::NONE;
}

void Song::getCurrentRootNoteAndScaleName(StringBuf& buffer) {
	char noteName[kNoteCodeStringBufferSize];
	int32_t isNatural = 1; // gets modified inside noteCodeToString to be 0 if sharp.
	noteCodeToString(currentSong->key.rootNote, noteName, &isNatural, true, useSharpsForNoteNames());

	buffer.append(noteName);
	if (display->haveOLED()) {
		buffer.append(" ");
		buffer.append(getScaleName(getCurrentScale()));
	}
}

void Song::displayCurrentRootNoteAndScaleName() {
	DEF_STACK_STRING_BUF(popupMsg, 40);
	getCurrentRootNoteAndScaleName(popupMsg);
	if (display->haveOLED()) {
		UI* currentUI = getCurrentUI();
		bool isSessionView = (currentUI == &sessionView || currentUI == &arrangerView);
		// only display pop-up if we're using 7SEG or we're not currently in Song / Arranger View
		if (isSessionView && !deluge::hid::display::OLED::isPermanentPopupPresent()) {
			sessionView.displayCurrentRootNoteAndScaleName(deluge::hid::display::OLED::main, popupMsg, true);
			deluge::hid::display::OLED::markChanged();
			return;
		}
	}
	display->displayPopup(popupMsg.c_str());
}

void Song::commandTranspose(int32_t interval) {
	if (Buttons::isShiftButtonPressed()) {
		adjustMasterTransposeInterval(interval);
	}
	else {
		transpose(interval);
	}
}

void Song::transpose(int32_t interval) {
	if (anyScaleModeClips()) {
		if (masterTransposeInterval != 0) {
			interval *= currentSong->masterTransposeInterval;
		}
		transposeAllScaleModeClips(interval);
		displayCurrentRootNoteAndScaleName();
	}
	else {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_TRANSPOSE));
	}
}

void Song::adjustMasterTransposeInterval(int32_t interval) {
	masterTransposeInterval += interval;
	if (masterTransposeInterval < 0) {
		masterTransposeInterval = 0;
	}
	displayMasterTransposeInterval();
}

void Song::displayMasterTransposeInterval() {
	DEF_STACK_STRING_BUF(popupMsg, 40);

	if (display->haveOLED()) {
		popupMsg.append("Transpose Interval: \n");
		if (masterTransposeInterval == 0) {
			popupMsg.append("Encoder");
		}
		else {
			popupMsg.appendInt(masterTransposeInterval);
			popupMsg.append(" Semitones");
		}
	}
	else {
		if (masterTransposeInterval == 0) {
			popupMsg.append("ENC");
		}
		else {
			popupMsg.appendInt(masterTransposeInterval);
		}
	}
	display->displayPopup(popupMsg.c_str());
}

ModelStackWithTimelineCounter* Song::setupModelStackWithCurrentClip(void* memory) {
	return setupModelStackWithTimelineCounter(memory, this, currentClip);
}

ModelStackWithThreeMainThings* Song::addToModelStack(ModelStack* modelStack) {
	return modelStack->addTimelineCounter(this)->addOtherTwoThingsButNoNoteRow(&globalEffectable, &paramManager);
}

ModelStackWithAutoParam* Song::getModelStackWithParam(ModelStackWithThreeMainThings* modelStack, int32_t paramID) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	if (modelStack) {
		modelStackWithParam = modelStack->getUnpatchedAutoParamFromId(paramID);
	}

	return modelStackWithParam;
}

namespace {
int64_t tempoScalar(Song& song) {
	return song.paramManager.getUnpatchedParamSet()->getClipValueStorage(params::UNPATCHED_TEMPO)->getUnclampedValue();
}

} // namespace

int32_t Song::clockTempo() {
	return deluge::tempo::clockValue(static_cast<int32_t>(std::lround(calculateBPM() * 100)));
}

void Song::followClockWithTempoScalar() {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithSongAsTimelineCounter(memory.data());
	auto* tempo_param = getModelStackWithParam(stack, params::UNPATCHED_TEMPO);
	int32_t tempo = clockTempo();
	// Tempo automation holds absolute tempos, so the clock leaves it, and the tempo used without it, alone.
	if (!tempo_param->autoParam->isAutomated()) {
		paramManager.getUnpatchedParamSet()->getClipValueStorage(params::UNPATCHED_TEMPO)->setValue(tempo);
	}
	clockTempoSetDirectly();
}

// After the clock was set other than by automation playback. Unautomated tempo already plays the clock's tempo.
// Automated tempo leaves the clock until the automation's value next changes, rather than at the next tick.
void Song::clockTempoSetDirectly() {
	bool automated = paramManager.getUnpatchedParamSet()->params[params::UNPATCHED_TEMPO].isAutomated();
	intBPM = automated ? deluge::tempo::clockValue(paramManager.getUnpatchedValueForRender(params::UNPATCHED_TEMPO))
	                   : clockTempo();
}

int64_t Song::setClockTempo(uint64_t newTimeBig) {
	int64_t scalar_before = tempoScalar(*this);
	setTimePerTimerTick(newTimeBig, false);
	followClockWithTempoScalar();
	return scalar_before;
}

int64_t Song::setClockTempoFromNumSamples(double newTempoSamples) {
	int64_t scalar_before = tempoScalar(*this);
	setTempoFromNumSamples(newTempoSamples, false);
	followClockWithTempoScalar();
	return scalar_before;
}

void Song::restoreClockTempo(uint64_t timePerTimerTick) {
	setTimePerTimerTick(timePerTimerTick, false);
	clockTempoSetDirectly();
}

void Song::updateBPMFromAutomation(bool force) {
	int32_t current_tempo = deluge::tempo::clockValue(paramManager.getUnpatchedValueForRender(params::UNPATCHED_TEMPO));
	if (force || current_tempo != intBPM) {
		setBPMInner(static_cast<float>(current_tempo) / 100, false);
		intBPM = current_tempo;
	}
}

void Song::changeThresholdRecordingMode(int8_t offset) {
	// have we displayed the current threshold recording mode?
	// if yes, allow user to edit threshold recording mode
	if (display->hasPopupOfType(PopupType::THRESHOLD_RECORDING_MODE)) {
		int8_t newThresholdRecordingMode = util::to_underlying(currentSong->thresholdRecordingMode);
		if (offset < 0) {
			newThresholdRecordingMode = std::clamp(int8_t(newThresholdRecordingMode + offset),
			                                       kFirstThresholdRecordingMode, newThresholdRecordingMode);
		}
		else if (offset > 0) {
			newThresholdRecordingMode = std::clamp(int8_t(newThresholdRecordingMode + offset),
			                                       newThresholdRecordingMode, kLastThresholdRecordingMode);
		}

		currentSong->thresholdRecordingMode = static_cast<ThresholdRecordingMode>(newThresholdRecordingMode);
	}

	displayThresholdRecordingMode();
}

void Song::displayThresholdRecordingMode() {
	DEF_STACK_STRING_BUF(popupMsg, 40);
	if (display->haveOLED()) {
		popupMsg.append("Threshold: ");
	}

	switch (currentSong->thresholdRecordingMode) {
	case ThresholdRecordingMode::OFF:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_DISABLED));
		break;

	case ThresholdRecordingMode::LOW:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_LOW));
		break;

	case ThresholdRecordingMode::MEDIUM:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_MEDIUM));
		break;

	case ThresholdRecordingMode::HIGH:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HIGH));
		break;

	default:
		break;
	}

	display->popupText(popupMsg.c_str(), PopupType::THRESHOLD_RECORDING_MODE);
}

/*
    // For each Clip in session and arranger
    ClipArray* clipArray = &sessionClips;
traverseClips:
    for (int32_t c = 0; c < clipArray->getNumElements(); c++) {
        Clip* clip = clipArray->getClipAtIndex(c);

    }
    if (clipArray != &arrangementOnlyClips) { clipArray = &arrangementOnlyClips; goto traverseClips; }



    // For each InstrumentClip in session and arranger
    ClipArray* clipArray = &sessionClips;
traverseClips:
    for (int32_t c = 0; c < clipArray->getNumElements(); c++) {
        Clip* clip = clipArray->getClipAtIndex(c);
        if (clip->type != ClipType::INSTRUMENT) continue;
        Clip* instrumentClip = (Clip*)clip;

    }
    if (clipArray != &arrangementOnlyClips) { clipArray = &arrangementOnlyClips; goto traverseClips; }



    // For each Clip in session
    for (int32_t c = 0; c < sessionClips.getNumElements(); c++) {
        Clip* clip = sessionClips.getClipAtIndex(c);

    }


    // For each Clip in arrangement
    for (int32_t c = 0; c < arrangementOnlyClips.getNumElements(); c++) {
        Clip* clip = arrangementOnlyClips.getClipAtIndex(c);

    }



    // For each Clip in session and arranger for specific Output
    int32_t numElements = sessionClips.getNumElements();
    bool doingArrangementClips = false;
traverseClips:
    for (int32_t c = 0; c < numElements; c++) {
        Clip* clip;
        if (!doingArrangementClips) {
            clip = sessionClips.getClipAtIndex(c);
            if (clip->output != output) continue;
        }
        else {
            ClipInstance* clipInstance = output->clipInstances.getElement(c);
            if (!clipInstance->clip) continue;
            if (!clipInstance->clip->isArrangementOnlyClip()) continue;
            clip = clipInstance->clip;
        }

    }
    if (!doingArrangementClips) { doingArrangementClips = true; numElements =
output->clipInstances.getNumElements(); goto traverseClips; }





    // For each Clip in session and arranger for specific Output - but if currentlySwappingInstrument, use master
list for arranger Clips ClipArray* clipArray = &sessionClips; bool doingClipsProvidedByOutput = false;
decideNumElements: int32_t numElements = clipArray->getNumElements(); traverseClips: for (int32_t c = 0; c <
numElements; c++) { Clip* clip; if (!doingClipsProvidedByOutput) { clip = clipArray->getClipAtIndex(c); if
(clip->output != output) continue;
        }
        else {
            ClipInstance* clipInstance = output->clipInstances.getElement(c);
            if (!clipInstance->clip) continue;
            if (!clipInstance->clip->isArrangementOnlyClip()) continue;
            clip = clipInstance->clip;
        }

    }
    if (!doingClipsProvidedByOutput && clipArray == &sessionClips) {
        if (currentlySwappingInstrument) { clipArray = &arrangementOnlyClips; goto decideNumElements; }
        else { doingClipsProvidedByOutput = true; numElements = output->clipInstances.getNumElements(); goto
traverseClips; }
    }
 */

//    for (Output* output = firstOutput; output; output = output->next) {
