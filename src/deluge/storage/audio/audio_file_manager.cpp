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

#include "storage/audio/audio_file_manager.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "io/midi/midi_device_manager.h"
#include "memory/general_memory_allocator.h"
#include "model/sample/sample.h"
#include "model/sample/sample_cache.h"
#include "model/sample/sample_reader.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/sample_folder_index.h"
#include "storage/cluster/cluster.h"
#include "storage/storage_manager.h"
#include "storage/wave_table/wave_table.h"
#include "storage/wave_table/wave_table_reader.h"
#include "util/try.h"

#include <algorithm>
#include <new>
#include <string.h>

extern "C" {
#include "RZA1/sdhi/inc/sdif.h"
#include "fatfs/diskio.h"
#include "fatfs/ff.h"

DWORD get_fat_from_fs(                      /* 0xFFFFFFFF:Disk error, 1:Internal error, 2..0x7FFFFFFF:Cluster status */
                      FATFS* fs, DWORD clst /* Cluster number to get the value */
);

LBA_t clst2sect(           /* !=0:Sector number, 0:Failed (invalid cluster#) */
                FATFS* fs, /* Filesystem object */
                DWORD clst /* Cluster# to be converted */
);

DRESULT disk_read_without_streaming_first(BYTE pdrv, BYTE* buff, DWORD sector, UINT count);

extern uint8_t currentlyAccessingCard;
}

AudioFileManager audioFileManager{};

// sd_async only calls these from the SD interrupt, or from sd_async_kick() and sd_async_check_timeout() with interrupts
// disabled. Being C, it can't hand us proof of that, so this is where it comes from.
bool sdAsyncNextRead(SdAsyncRead* read) {
	ISRCriticalSectionGuard guard;
	return audioFileManager.nextClusterRead(*read, guard);
}

void sdAsyncReadDone(void* /*user*/, int error) {
	ISRCriticalSectionGuard guard;
	audioFileManager.clusterReadDone(error, guard);
}

AudioFileManager::AudioFileManager() {
	highestUsedAudioRecordingNumber.fill(-1);
	highestUsedAudioRecordingNumberNeedsReChecking.set();
}

void AudioFileManager::firstCardRead() {
	if (cardReadOnce) {
		cardReinserted();
	}
	else {
		init();
	}
}

PLACE_SDRAM_TEXT void AudioFileManager::init() {

	clusterBeingLoaded = nullptr;
	sd_async_init(SD_PORT, sdAsyncNextRead, sdAsyncReadDone);

	Error error = StorageManager::initSD();
	if (error == Error::NONE) {
		Cluster::setSize(fileSystem.csize * 512);

		D_PRINTLN("Cluster::size  %d clusterSizeMagnitude  %d", Cluster::size, Cluster::size_magnitude);
		cardEjected = false;
		cardReadOnce = true;
	}

	else {
		Cluster::setSize(Cluster::kSizeFAT16Max);
		cardEjected = true;
	}

	clusterSizeAtBoot = Cluster::size;
}

void AudioFileManager::cardReinserted() {

	cardDisabled = false;
	sampleFolderIndex.clear(); // Its folders were on the old card, in blocks sized for its Clusters

	// They were read from the old card. Ones still being previewed go once they're stolen or evicted.
	for (int32_t i = previewWaveTables_.size() - 1; i >= 0; i--) {
		WaveTable* waveTable = previewWaveTables_[i];
		if (waveTable != nullptr && !waveTable->numReasonsToBeLoaded) {
			forgetPreviewWaveTable(waveTable);
			waveTable->~WaveTable();
			delugeDealloc(waveTable);
		}
	}

	for (int32_t i = 0; i < kNumAudioRecordingFolders; i++) {
		highestUsedAudioRecordingNumberNeedsReChecking[i] = true;
	}

	// If cluster size has increased, we're in trouble
	if (fileSystem.csize * 512 > Cluster::size) {

		// But, if it's still not as big as it was when we booted up, that's still manageable
		if (fileSystem.csize * 512 <= clusterSizeAtBoot) {
			goto clusterSizeChangedButItsOk;
		}

		D_PRINTLN("cluster size increased and we're in trouble");
		cardDisabled = true;
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_REBOOT_TO_USE_THIS_SD_CARD));
	}

	// If cluster size decreased, we have to stop all current samples from ever sounding again. Pretty big trouble
	// really...
	else if (fileSystem.csize * 512 < Cluster::size) {

clusterSizeChangedButItsOk:
		D_PRINTLN("cluster size changed, and smaller than original so it's ok");
		AudioEngine::killAllVoices(); // Will also stop synth voices - too bad.

		for (int32_t e = 0; e < audioFiles.getNumElements(); e++) {
			AudioFile* thisAudioFile = (AudioFile*)audioFiles.getElement(e);

			// If AudioFile isn't used currently, take this opportunity to remove it from memory
			if (!thisAudioFile->numReasonsToBeLoaded) {
				deleteUnusedAudioFileFromMemory(*thisAudioFile, e);
				e--;
			}

			// Otherwise, mark the sample as unplayable
			else {
				if (thisAudioFile->type == AudioFileType::SAMPLE) {
					((Sample*)thisAudioFile)->unplayable = true;
				}
			}
		}

		// That was all a pain, but now we can update the cluster size
		Cluster::setSize(fileSystem.csize * 512);
	}

	// Or if cluster size stayed the same...
	else {
		// Go through every Sample in memory
		for (int32_t e = 0; e < audioFiles.getNumElements(); e++) {

			AudioFile* thisAudioFile = (AudioFile*)audioFiles.getElement(e);

			// If Sample isn't used currently, take this opportunity to remove it from memory
			if (!thisAudioFile->numReasonsToBeLoaded) {
				deleteUnusedAudioFileFromMemory(*thisAudioFile, e);
				e--;
			}

			// Or if it is still used by someone...
			else {
				if (thisAudioFile->type == AudioFileType::SAMPLE) {
					// Check the Sample's file still exists
					FIL sampleFile;
					char const* filePath = ((Sample*)thisAudioFile)->tempFilePathForRecording.get();
					if (!*filePath) {
						filePath = thisAudioFile->filePath.get();
					}

					FRESULT result = f_open(&sampleFile, filePath, FA_READ);
					if (result != FR_OK) {
						D_PRINTLN("couldn't open file");
						((Sample*)thisAudioFile)->markAsUnloadable();
						continue;
					}

					uint32_t firstSector = clst2sect(&fileSystem, sampleFile.obj.sclust);

					f_close(&sampleFile);

					// If address of first sector remained unchanged, we can be sure enough that the file hasn't been
					// changed
					if (firstSector == ((Sample*)thisAudioFile)->clusters.getElement(0)->sdAddress) {}

					// Otherwise
					else {
						((Sample*)thisAudioFile)->markAsUnloadable();
						continue;
					}

					// Or if we're still here, the file's fine - who knows, maybe it's even fine again after it wasn't
					// for a while (e.g. if the user temporarily had a different card inserted)
					((Sample*)thisAudioFile)->unloadable = false;
				}
			}
		}
	}

	MIDIDeviceManager::readDevicesFromFile(); // Hopefully we can do this now. It'll only happen if it
	                                          // wasn't able to do it before.
}

// Call this after deleting the current (or in other words previous) Song from memory - meaning there won't be any
// further reason we'd ever move these temp samples into the permanent sample folder, meaning we don't want them in
// memory listed with their would-be real permanent filenames. Also, we won't be needing to play them back again. You
// must not call this during the card or audio routines.
void AudioFileManager::deleteAnyTempRecordedSamplesFromMemory() {

	// The waveform renderer may hold reasons on Samples we're about to delete regardless of their reasons
	waveformRenderer.releaseAllLoads();
	releaseAllPrefetches();

	// Also though, in case any of these Samples were still being recorded before the Song-delete, we need to make sure
	// SampleRecorder::cardRoutine() gets called first to "detach" the Sample from the recorder. So, do this:
	AudioEngine::doRecorderCardRoutines();

	for (int32_t e = 0; e < audioFiles.getNumElements(); e++) {
		AudioFile* audioFile = (AudioFile*)audioFiles.getElement(e);

		if (audioFile->type == AudioFileType::SAMPLE) {
			// If it's a temp-recorded one - and its SampleRecorder isn't still writing it (see below). A recorder
			// that's still finishing the file keeps a pointer to the Sample and writes its clusters, so the Sample
			// stays until the recorder is done; it no longer belongs to any Song, so it'll be freed once unused.
			if (!((Sample*)audioFile)->tempFilePathForRecording.isEmpty()
			    && !AudioEngine::isSampleBeingRecorded((Sample*)audioFile)) {

				// if (ALPHA_OR_BETA_VERSION && audioFile->numReasons) FREEZE_WITH_ERROR("E281"); // It definitely
				// shouldn't still have any reasons
				//  No - it could still have a reason - the reason of its SampleRecorder. Scenario where this happened
				//  was: recording AudioClip (instance) into Arranger when loading a new song, first causes Arranger
				//  playback to switch to Session playback, which causes finishLinearRecording() on AudioClip, so when
				//  song-swap does happen, the AudioClip no longer has a recorder, so the recorder doesn't clear stuff,
				//  and it's still not quite yet finalized the file, so still holds the "reason" to the Sample.
				//  TODO: although the Sample doesn't store a pointer to the SampleRecorder, we could easily search for
				//  it - and delete it and its "reason"?

				// We know Sample belonged to an AudioClip originally because only those ones can be TEMP
				highestUsedAudioRecordingNumberNeedsReChecking[util::to_underlying(AudioRecordingFolder::CLIPS)] = true;

				// We may have deleted several, so do make sure we go and re-check from 0
				highestUsedAudioRecordingNumber[util::to_underlying(AudioRecordingFolder::CLIPS)] = -1;

				deleteUnusedAudioFileFromMemory(*audioFile, e);
				e--;
			}
		}
	}
}

// Oi, don't even think about modifying this to take a Sample* pointer - cos the whole Sample could get deleted during
// the card access.
Error AudioFileManager::getUnusedAudioRecordingFilePath(String& filePath, String* tempFilePathForRecording,
                                                        AudioRecordingFolder folder, uint32_t* getNumber,
                                                        const char* channelName, String* songName) {
	const auto folderID = util::to_underlying(folder);

	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
		return error;
	}
	// this caches the last used numbers in the main folders to avoid repeated reads. This is probably good there since
	// some people have hundreds of recordings, but it's unnecessary for song specific folders since the number of
	// recordings will be much smaller
	if (highestUsedAudioRecordingNumberNeedsReChecking[folderID]) {

		auto maybeDIR = staticDIR.open(audioRecordingFolderNames[folderID]);
		if (maybeDIR) {
			staticDIR = *maybeDIR;

			while (true) {
				loadAnyEnqueuedClusters();
				/* Read a directory item */
				staticFNO = D_TRY_CATCH(staticDIR.read(), error, {
					return Error::SD_CARD; // error if invalid
				});

				if (__builtin_expect((*(uint32_t*)staticFNO.altname & 0x00FFFFFF) == 0x00434552, 1)) { // "REC"
					if (*(uint32_t*)&staticFNO.altname[8] == 0x5641572E) {                             // ".WAV"

						int32_t thisSlot = memToUIntOrError(&staticFNO.altname[3], &staticFNO.altname[8]);
						if (thisSlot == -1) {
							continue;
						}

						if (thisSlot > highestUsedAudioRecordingNumber[folderID]) {
							highestUsedAudioRecordingNumber[folderID] = thisSlot;
						}
					}
				}
				else if (!staticFNO.altname[0]) {
					break; /* Break on end of dir */
				}
			}
			// f_closedir(&staticDIR);
		}

		highestUsedAudioRecordingNumberNeedsReChecking[folderID] = false;
	}

	highestUsedAudioRecordingNumber[folderID]++;

	D_PRINTLN("new file: --------------  %d", highestUsedAudioRecordingNumber[folderID]);

	error = filePath.set(audioRecordingFolderNames[folderID]);
	if (error != Error::NONE) {
		return error;
	}

	bool doingTempFolder = (folder == AudioRecordingFolder::CLIPS);
	if (doingTempFolder) {
		error = tempFilePathForRecording->set(audioRecordingFolderNames[folderID]);
		if (error != Error::NONE) {
			return error;
		}
		error = tempFilePathForRecording->concatenate("/TEMP");
		if (error != Error::NONE) {
			return error;
		}
	}

	// default to putting it in the main folder if the song isn't named
	if (songName->isEmpty()) {
		error = filePath.concatenate("/REC");
		if (error != Error::NONE) {
			return error;
		}
		error = filePath.concatenateInt(highestUsedAudioRecordingNumber[folderID], 5);
		if (error != Error::NONE) {
			return error;
		}
		error = filePath.concatenate(".WAV");
		if (error != Error::NONE) {
			return error;
		}

		if (doingTempFolder) {
			error = tempFilePathForRecording->concatenate(&filePath.get()[strlen(audioRecordingFolderNames[folderID])]);
			if (error != Error::NONE) {
				return error;
			}
		}
	}
	// otherwise file it under the song name
	else {
		char namedPath[255]{0};
		char tempPath[255]{0};
		int i = 0;
		// If the name's too long to fit, snprintf() cuts off the number, every try gives the same name, and once that
		// file exists we'd look for a free one forever
		auto formatPath = [&](char* path, char const* folder) {
			int length =
			    snprintf(path, sizeof(namedPath), "%s/%s/%s_%03d.wav", folder, songName->get(), channelName, i);
			return length >= 0 && length < (int)sizeof(namedPath) && i < 10000;
		};
		bool changed = true;
		// iterate through the main and temp folders until we find a path that's free in both
		while (changed) {
			changed = false;
			if (!formatPath(namedPath, filePath.get())) {
				return Error::UNSPECIFIED;
			}
			while (StorageManager::fileExists(namedPath)) {
				if (!formatPath(namedPath, filePath.get())) {
					return Error::UNSPECIFIED;
				}
				i++;
				changed = true;
			}
			if (doingTempFolder) {
				if (!formatPath(tempPath, tempFilePathForRecording->get())) {
					return Error::UNSPECIFIED;
				}

				while (StorageManager::fileExists(tempPath)) {
					if (!formatPath(tempPath, tempFilePathForRecording->get())) {
						return Error::UNSPECIFIED;
					}
					i++;
					changed = true;
				}
			}
		}
		error = filePath.set(namedPath);
		if (error != Error::NONE) {
			return error;
		}
		if (doingTempFolder) {
			error = tempFilePathForRecording->set(tempPath);
			if (error != Error::NONE) {
				return error;
			}
		}
	}

	*getNumber = highestUsedAudioRecordingNumber[folderID];

	return Error::NONE;
}

// Returns false if exists but can't be deleted
bool AudioFileManager::tryToDeleteAudioFileFromMemoryIfItExists(char const* filePath) {
	bool foundExact;

	for (int32_t t = 0; t < 2; t++) { // Got to do this twice, just in case there's a Sample and a WaveTable.

		int32_t i = audioFiles.search(filePath, GREATER_OR_EQUAL, &foundExact);
		if (!foundExact) {
			return true; // We're fine, it didn't exist
		}

		// Ok, it's in memory. Can we delete it - is it unused?
		AudioFile* audioFile = (AudioFile*)audioFiles.getElement(i);
		if (audioFile->numReasonsToBeLoaded) {
			return false; // Alert - not only is it in memory, but it also can't be deleted
		}

		// Ok, it's unused. Delete it.
		deleteUnusedAudioFileFromMemory(*audioFile, i);
	}
	return true; // We're fine - it got deleted
}

void AudioFileManager::deleteUnusedAudioFileFromMemoryIndexUnknown(AudioFile& audioFile) {
	int32_t i = audioFiles.searchForExactObject(&audioFile);
	if (i >= 0) {
		deleteUnusedAudioFileFromMemory(audioFile, i);
	}
	else if (forgetPreviewWaveTable(&audioFile)) {
		audioFile.~AudioFile();
		delugeDealloc(&audioFile);
	}
	else {
#if ALPHA_OR_BETA_VERSION
		FREEZE_WITH_ERROR("E401"); // Leo got. And me! But now I've solved.
#endif
	}
}

bool AudioFileManager::forgetPreviewWaveTable(AudioFile const* audioFile) {
	auto it = std::ranges::find(previewWaveTables_, audioFile);
	if (it == previewWaveTables_.end()) {
		return false;
	}
	std::move(it + 1, previewWaveTables_.end(), it);
	previewWaveTables_.back() = nullptr;
	return true;
}

void AudioFileManager::rememberPreviewWaveTable(WaveTable* waveTable) {
	WaveTable* evicted = previewWaveTables_.back();
	std::move_backward(previewWaveTables_.begin(), previewWaveTables_.end() - 1, previewWaveTables_.end());
	previewWaveTables_[0] = waveTable;
	// Only the newest one is ever previewed, and the previous preview is stopped before a new one loads.
	if (evicted != nullptr) {
		if (evicted->numReasonsToBeLoaded) {
			FREEZE_WITH_ERROR("E447");
		}
		evicted->~WaveTable();
		delugeDealloc(evicted);
	}
}

void AudioFileManager::deleteUnusedAudioFileFromMemory(AudioFile& audioFile, int32_t i) {

	// Remove AudioFile from memory
	audioFiles.removeElement(i);
	// audioFile->remove(); // Remove from the unused AudioFiles list, where this already must have been. Actually
	// no, the destructor does this anyway.
	audioFile.~AudioFile();
	delugeDealloc(&audioFile);
}

bool AudioFileManager::ensureEnoughMemoryForOneMoreAudioFile() {

	return audioFiles.ensureEnoughSpaceAllocated(1);
}

Error AudioFileManager::setupAlternateAudioFileDir(String& newPath, char const* rootDir,
                                                   const char* songFilenameWithoutExtension) {

	Error error = newPath.set(rootDir);
	if (error != Error::NONE) {
		return error;
	}

	error = newPath.concatenate("/");
	if (error != Error::NONE) {
		return error;
	}

	error = newPath.concatenate(songFilenameWithoutExtension);
	if (error != Error::NONE) {
		return error;
	}

	return Error::NONE;
}

Error AudioFileManager::setupAlternateAudioFilePath(String& newPath, int32_t dirPathLength, String& oldPath) {
	Error error = newPath.concatenateAtPos(&oldPath.get()[8], dirPathLength); // The [8] skips us past "SAMPLES/"
	if (error != Error::NONE) {
		return error;
	}

	int32_t pos = dirPathLength;

	while (true) {
		char const* newPathChars = newPath.get();
		char const* slashAddress = strchr(&newPathChars[pos], '/');
		if (!slashAddress) {
			break;
		}
		int32_t slashPos = (uint32_t)slashAddress - (uint32_t)newPathChars;
		Error error = newPath.setChar('_', slashPos);
		if (error != Error::NONE) {
			return error;
		}
		pos = slashPos + 1;
	}

	return Error::NONE;
}

namespace {
/// Finds a sample file through SampleFolderIndex, without opening it. Returns false if it doesn't know the file.
bool findInSampleFolderIndex(char const* filePath, FilePointer& filePointer) {
	std::optional<FilePointer> found = sampleFolderIndex.find(filePath);
	if (!found) {
		return false;
	}
	filePointer = *found;
#ifdef SAMPLE_FOLDER_INDEX_VERIFY // Testing only: check against the normal way
	if (f_open(&smDeserializer.readFIL, filePath, FA_READ) != FR_OK
	    || smDeserializer.readFIL.obj.sclust != filePointer.sclust
	    || smDeserializer.readFIL.obj.objsize != filePointer.objsize) {
		FREEZE_WITH_ERROR("SFI1");
	}
#endif
	return true;
}
} // namespace

AudioFile* AudioFileManager::getAudioFileFromFilename(String& filePath, bool mayReadCard, Error* error,
                                                      FilePointer* suppliedFilePointer, AudioFileType type,
                                                      bool makeWaveTableWorkAtAllCosts, bool fastPreview) {

	*error = Error::NONE;

	if (fastPreview && type == AudioFileType::WAVETABLE) {
		for (auto it = previewWaveTables_.begin(); it != previewWaveTables_.end() && *it != nullptr; ++it) {
			if (!strcasecmp((*it)->filePath.get(), filePath.get())) {
				std::rotate(previewWaveTables_.begin(), it, it + 1);
				return previewWaveTables_[0];
			}
		}
	}

	String backedUpFilePath;

	// See if it's already in memory.
	bool foundExact;
	int32_t audioFileI = audioFiles.search(filePath.get(), GREATER_OR_EQUAL, &foundExact);

	// If that basic search by the file's "normal" path already found it, then great.
	if (foundExact) {
successfullyFoundInMemory:
		AudioFile* foundAudioFile = (AudioFile*)audioFiles.getElement(audioFileI);

		// If correct type...
		if (foundAudioFile->type == type) {
			return foundAudioFile;
		}

		// Otherwise, see if a neighbouring one has the right type
		int32_t tryOffset = -1;

		if (audioFileI >= 1) {
doTryOffset:
			AudioFile* foundAudioFile2 = (AudioFile*)audioFiles.getElement(audioFileI + tryOffset);

			if (foundAudioFile2->type == type && !strcasecmp(filePath.get(), foundAudioFile2->filePath.get())) {
				return foundAudioFile2;
			}
		}

		if (tryOffset == -1 && audioFileI < audioFiles.getNumElements() - 1) {
			tryOffset = 1;
			goto doTryOffset;
		}

		// If here, we didn't find the correct type, but we did find an AudioFile for the correct filePath, just the
		// wrong type.

		// If we want WaveTable but got Sample, we can convert. (Otherwise, we can't.)
		if (type == AudioFileType::WAVETABLE) {

			// Stereo files can never be WaveTables
			if (((Sample*)foundAudioFile)->numChannels != 1) {
				*error = Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO;
				return NULL;
			}

			// And if the user isn't insisting, then some other signs show that we probably don't want to load this
			// as a WaveTable
			if (!makeWaveTableWorkAtAllCosts) {
				if (isAiffFilename(foundAudioFile->filePath.get())) {
notLoadableAsWaveTable:
					*error = Error::FILE_NOT_LOADABLE_AS_WAVETABLE;
					return NULL;
				}

				// If this isn't actually a wavetable-specifying file or at least a wavetable-looking length, and
				// the user isn't insisting, then opt not to do it.
				if (!((Sample*)foundAudioFile)->fileExplicitlySpecifiesSelfAsWaveTable) {
					if (((Sample*)foundAudioFile)->lengthInSamples & 2047) {
						goto notLoadableAsWaveTable;
					}
				}
			}

			void* waveTableMemory = GeneralMemoryAllocator::get().allocStealable<WaveTable>();
			if (!waveTableMemory) {
				*error = Error::INSUFFICIENT_RAM;
				return NULL;
			}

			WaveTable* newWaveTable = new (waveTableMemory) WaveTable;
			newWaveTable->fastPreview = fastPreview;

			newWaveTable->addReason(); // So it's protected while setting up.
			foundAudioFile->addReason();

			*error = newWaveTable->setup((Sample*)foundAudioFile);
			if (*error != Error::NONE) {
waveTableCloneError:
				newWaveTable->~WaveTable();
				delugeDealloc(waveTableMemory);
				return NULL;
			}

			if (fastPreview) {
				rememberPreviewWaveTable(newWaveTable);
			}
			else {
				*error = audioFiles.insertElement(newWaveTable);
			}

			newWaveTable->removeReason("E397");
			foundAudioFile->removeReason("E398");

			if (*error != Error::NONE) {
				goto waveTableCloneError;
			}

			return newWaveTable;
		}

		// Or if we want Sample but got Wavetable, can't convert, so we'll have to load from file after all. Reset
		// filePath if needed (pretty unlikely scenario).
		else {
			if (!backedUpFilePath.isEmpty()) {
				filePath.set(&backedUpFilePath);
			}
		}
	}

	// Or, if that didn't find the audio file in memory...
	else {

		// If we're loading a preset (not a Song, and not just browsing audio files), we should search in memory for
		// the alternate path
		if (alternateLoadDirStatus == AlternateLoadDirStatus::MIGHT_EXIST
		    || alternateLoadDirStatus == AlternateLoadDirStatus::DOES_EXIST) {
			if (thingTypeBeingLoaded != ThingType::SONG) {
				String searchPath;
				searchPath.set(&alternateAudioFileLoadPath);
				*error = searchPath.concatenate("/");
				if (*error != Error::NONE) {
					goto tryLoadingFromCard;
				}
				char const* fileName = getFileNameFromEndOfPath(filePath.get());
				*error = searchPath.concatenate(fileName);
				if (*error != Error::NONE) {
					goto tryLoadingFromCard;
				}

				audioFileI = audioFiles.search(searchPath.get(), GREATER_OR_EQUAL, &foundExact);
				if (foundExact) {
					// Tiny bit cheeky, but we're going to update the file path actually stored in the AudioFile to
					// reflect this alternate location, which will no longer be considered alternate.
					backedUpFilePath.set(&filePath); // First we back up the original filePath.
					filePath.set(&searchPath);
					goto successfullyFoundInMemory;
				}
			}
		}
	}

tryLoadingFromCard:
	// Otherwise, try and load it in
	if (!mayReadCard) {
		return NULL;
	}

	if (cardDisabled) {
		*error = Error::SD_CARD;
		return NULL;
	}

	// Deactivated this because it stuff up the sampleI we already found
	/*
	if (!ensureEnoughMemoryForOneMoreSample()) {
	    *error = Error::INSUFFICIENT_RAM;
	    return NULL;
	}
	*/

	String usingAlternateLocation;

	FilePointer effectiveFilePointer;

	// If we got given a FilePointer, it's easy
	if (suppliedFilePointer) {
		effectiveFilePointer = *suppliedFilePointer;
	}

	// Otherwise go on the filePath
	else {

		bool alreadyTriedRegular = false;
		FRESULT result;

		// If we know the alternate load directory actually exists, then we should try that first, cos there's a
		// high chance the file is in there
		if (alternateLoadDirStatus == AlternateLoadDirStatus::DOES_EXIST) {

tryAlternateDoesExist:
			String proposedFileName;
			char const* proposedFileNamePointer;
			bool alreadyTriedSecondAlternate;

			// We'll first try the long file name, which contains all the folder names from the original path. This
			// is how collect-media saves look - for Songs. But, if that original path didn't begin with "SAMPLES/",
			// we can't do that.
			if (memcasecmp(filePath.get(), "SAMPLES/", 8)) {
				goto tryNextAlternate;
			}

			*error = setupAlternateAudioFilePath(proposedFileName, 0, filePath);
			if (*error != Error::NONE) {
				return nullptr; // This is to generate just the name of the file - not an entire path with folders -
				                // despite the function being called ...Path.
			}

			alreadyTriedSecondAlternate = false;

tryAnAlternate:
			proposedFileNamePointer = proposedFileName.get();
			result = create_name(&alternateLoadDir, &proposedFileNamePointer);
			if (result != FR_OK) {
				goto alternateFailed; // Can only fail if filename too weird.
			}

			result = dir_find(&alternateLoadDir);

			if (result != FR_OK) {
alternateFailed:
				if (!alreadyTriedSecondAlternate) {
tryNextAlternate:
					// Next up we'll try looking for just the filename that the original file had, without any added
					// folder names. This allows users to copy files into folders for instruments more easily, and
					// have them load.
					alreadyTriedSecondAlternate = true;
					char const* fileName = getFileNameFromEndOfPath(filePath.get());
					*error = proposedFileName.set(fileName);
					if (*error != Error::NONE) {
						return NULL;
					}
					goto tryAnAlternate;
				}
				if (alreadyTriedRegular) {
					goto notFound;
				}
				else {
					goto tryRegular;
				}
			}

			// Ok, found file - in the alternate location.
			effectiveFilePointer.sclust = ld_clust(&fileSystem, alternateLoadDir.dir);
			effectiveFilePointer.objsize = ld_dword(alternateLoadDir.dir + DIR_FileSize);

			usingAlternateLocation.set(&alternateAudioFileLoadPath);
			*error = usingAlternateLocation.concatenate("/");
			if (*error != Error::NONE) {
				return NULL;
			}
			*error = usingAlternateLocation.concatenate(&proposedFileName);
			if (*error != Error::NONE) {
				return NULL;
			}

			if (thingTypeBeingLoaded == ThingType::SYNTH || thingTypeBeingLoaded == ThingType::KIT) {
				// Special rule for loading presets with files in their dedicated "alternate" folder: must update
				// the AudioFile's filePath to point to that alternate location - and then treat them as normal (not
				// alternate).
				filePath.set(&usingAlternateLocation);
				usingAlternateLocation.clear();
			}
		}

		// Otherwise, try the regular file path
		else {
tryRegular:
			// Quicker when lots of files are being loaded from one folder - and if it can't help, the normal way below
			if (!findInSampleFolderIndex(filePath.get(), effectiveFilePointer)) {
				result = f_open(&smDeserializer.readFIL, filePath.get(), FA_READ);

				// If that didn't work, try the alternate load directory, if we didn't already and it potentially
				// exists
				if (result != FR_OK) {

					if (alternateLoadDirStatus == AlternateLoadDirStatus::MIGHT_EXIST) {

						result = f_opendir(&alternateLoadDir, alternateAudioFileLoadPath.get());
						if (result != FR_OK) {
							alternateLoadDirStatus = AlternateLoadDirStatus::NOT_FOUND;
							goto notFound;
						}

						alternateLoadDirStatus = AlternateLoadDirStatus::DOES_EXIST;

						alreadyTriedRegular = true;
						goto tryAlternateDoesExist;
					}

notFound:
					*error = Error::FILE_UNREADABLE;
					return NULL;
				}

				// Ok, found file.
				effectiveFilePointer.sclust = activeDeserializer->readFIL.obj.sclust;
				effectiveFilePointer.objsize = activeDeserializer->readFIL.obj.objsize;
			}
		}
	}

	// 0-byte files not allowed.
	if (!effectiveFilePointer.objsize) {
		*error = Error::FILE_CORRUPTED;
cantLoadFile:
		// if (!suppliedFilePointer) f_close(&fileSystemStuff.currentFile);
		return NULL;
	}

	// Files bigger than 1GB not allowed
	else if (effectiveFilePointer.objsize > kMaxFileSize) {
		*error = Error::FILE_TOO_BIG;
		goto cantLoadFile;
	}

	uint32_t numClusters = ((effectiveFilePointer.objsize - 1) >> Cluster::size_magnitude) + 1;

	int32_t memorySizeNeeded = (type == AudioFileType::SAMPLE) ? sizeof(Sample) : sizeof(WaveTable);

	void* audioFileMemory = GeneralMemoryAllocator::get().allocStealable<AudioFile>(memorySizeNeeded);
	if (!audioFileMemory) {
ramError:
		*error = Error::INSUFFICIENT_RAM;
		goto cantLoadFile;
	}

	char readerMemory[sizeof(SampleReader)];
	AudioFileReader* reader;

	AudioFile* audioFile;
	if (type == AudioFileType::SAMPLE) {
		audioFile = new (audioFileMemory) Sample;
		audioFile->addReason(); // So it's protected while setting up. Must do this before calling initialize().
		*error = ((Sample*)audioFile)->initialize(numClusters);
		if (*error != Error::NONE) { // Very rare, only if not enough RAM
			audioFile->~AudioFile();
			delugeDealloc(audioFileMemory);
			goto cantLoadFile;
		}

		reader = new (readerMemory) SampleReader;
	}
	else {
		audioFile = new (audioFileMemory) WaveTable;
		((WaveTable*)audioFile)->fastPreview = fastPreview;
		audioFile->addReason(); // So it's protected while setting up.
		reader = new (readerMemory) WaveTableReader;
	}

	audioFile->filePath.set(&filePath);
	audioFile->loadedFromAlternatePath.set(&usingAlternateLocation);

	reader->currentClusterIndex = -1;
	reader->audioFile = audioFile;
	reader->fileSize = effectiveFilePointer.objsize;
	reader->byteIndexWithinCluster = Cluster::size;

	// If Sample, we go directly to god-mode and get the cluster addresses.
	if (type == AudioFileType::SAMPLE) {

		// Store the address of each of the file's clusters.
		uint32_t currentClusterIndex = 0;
		uint32_t currentSDCluster =
		    effectiveFilePointer.sclust; // Start with first cluster, whose address we already got.

		while (true) {

			((Sample*)audioFile)->clusters.getElement(currentClusterIndex)->sdAddress =
			    clst2sect(&fileSystem, currentSDCluster);

			currentClusterIndex++;
			if (currentClusterIndex >= numClusters) {
				break;
			}

			currentSDCluster = get_fat_from_fs(&fileSystem, currentSDCluster);

			if (currentSDCluster == 0xFFFFFFFF || currentSDCluster < 2) {
				break;
			}
		}

		// if (!suppliedFilePointer) f_close(&fileSystemStuff.currentFile);

		((SampleReader*)reader)->currentCluster = NULL;
	}

	// Or if WaveTable, we're going to read the file more normally through FatFS, so we want to "open" it.
	else {
		StorageManager::openFilePointer(&effectiveFilePointer, smDeserializer); // It never returns fail.
	}

	// Read top-level RIFF headers
	uint32_t topHeader[3];
	*error = reader->readBytes((char*)topHeader, 3 * 4);
	if (*error != Error::NONE) {
		goto ensureSafeThenCheckError;
	}

	if (topHeader[0] == 0x46464952       // "RIFF"
	    && topHeader[2] == 0x45564157) { // "WAVE"
		*error = audioFile->loadFile(reader, false, makeWaveTableWorkAtAllCosts);
	}
	else if (topHeader[0] == 0x4D524F46       // "FORM"
	         && topHeader[2] == 0x46464941) { // "AIFF"
		*error = audioFile->loadFile(reader, true, makeWaveTableWorkAtAllCosts);
	}
	else {
		*error = Error::FILE_UNSUPPORTED;
	}

ensureSafeThenCheckError:
	if (type == AudioFileType::SAMPLE) {
		auto& sampleReader = static_cast<SampleReader&>(*reader);
		if (sampleReader.currentCluster) {
			removeReasonFromCluster(*sampleReader.currentCluster, "E030");
		}
	}
	else {
		// f_close(&fileSystemStuff.currentFile);
	}

	if (*error != Error::NONE) {
audioFileError:
		audioFile->~AudioFile(); // Have to call this! This removes the pointers back to the Sample / SampleClusters
		                         // from any Clusters.
		delugeDealloc(audioFileMemory);
		return NULL;
	}

	if (type == AudioFileType::WAVETABLE && fastPreview) {
		rememberPreviewWaveTable((WaveTable*)audioFile);
	}
	else {
		*error = audioFiles.insertElement(audioFile);
		if (*error != Error::NONE) {
			goto audioFileError;
		}
	}

	audioFile->finalizeAfterLoad(effectiveFilePointer.objsize);

	audioFile->removeReason("E399");

	return audioFile;
}

#define REPORT_LOAD_TIME 0

// Returns 0 if there's nothing to read
static int32_t numSectorsToRead(Cluster const& cluster) {
	Sample const* sample = cluster.sample;
	int32_t numSectors = Cluster::size >> 9;

	// If this is the last Cluster, and we do know what the audio data length is...
	if (sample->audioDataLengthBytes && sample->audioDataLengthBytes != 0x8FFFFFFFFFFFFFFF) {
		uint32_t audioDataEndPosBytes = sample->audioDataLengthBytes + sample->audioDataStartPosBytes;
		uint32_t startByteThisCluster = cluster.clusterIndex << Cluster::size_magnitude;
		int32_t bytesToRead = audioDataEndPosBytes - startByteThisCluster;
		if (bytesToRead <= 0) {
			return 0; // Shouldn't really still happen
		}
		if (bytesToRead < Cluster::size) {
			numSectors = ((bytesToRead - 1) >> 9) + 1;
		}
		// Otherwise, just leave it at the normal number of sectors
	}
	return numSectors;
}

bool AudioFileManager::loadCluster(Cluster& cluster, int32_t minNumReasonsAfter) {

	if (currentlyAccessingCard) {
		return false; // Could happen if we're trying to render a waveform but we're actually already inside the SD
		              // routine
	}

	// I don't think these should happen...
	if (clusterBeingLoaded != nullptr) {
		return false;
	}

	if (AudioEngine::audioRoutineLocked) {
		return false;
	}

	clusterBeingLoaded = &cluster;
	minNumReasonsForClusterBeingLoaded = minNumReasonsAfter + 1;

	Sample* sample = cluster.sample;

	if (cluster.type != Cluster::Type::SAMPLE) {
		FREEZE_WITH_ERROR("E205"); // Chris F got this, so gonna leave checking in release build
	}

#if ALPHA_OR_BETA_VERSION
	if (cluster.numReasonsToBeLoaded <= 0) {
		// Ok, I think we know there's at least 1 reason at the point this function's called, because
		FREEZE_WITH_ERROR("E204");
	}
	// it'd only be in the loading queue if it had a "reason".
#endif
	if (!sample) {
		FREEZE_WITH_ERROR("E206");
		clusterBeingLoaded = nullptr;
		return false; // sample is dereferenced below
	}

	// So that it can't accidentally hit 0 reasons while we're loading it,
	// cos then it might get deallocated.
	cluster.addReason();

	if (false) {
getOutEarly:
		clusterBeingLoaded = nullptr;
		removeReasonFromCluster(cluster, "E033");
		return false;
	}

	int32_t numSectors = numSectorsToRead(cluster);
	if (numSectors == 0) {
		goto getOutEarly;
	}

#if ALPHA_OR_BETA_VERSION
	if ((uint32_t)cluster.data & 0b11) {
		D_PRINTLN("SD read address misaligned by  %d", (int32_t)((uint32_t)cluster.data & 0b11));
	}
#endif

	AudioEngine::logAction("loadCluster");

#if REPORT_LOAD_TIME
	uint16_t startTime = MTU2.TCNT_0;
#endif

	// The Cluster has been repurposed, so don't read sample data into its memory
	if (cluster.type != Cluster::Type::SAMPLE) {
		FREEZE_WITH_ERROR("i023"); // Happened to me while thrash testing with reduced RAM
		goto getOutEarly;
	}

#if ALPHA_OR_BETA_VERSION
	if (cluster.numReasonsToBeLoaded < minNumReasonsAfter + 1) {
		FREEZE_WITH_ERROR("i039"); // It's +1 because we haven't removed this function's "reason" yet.
	}
#endif

	DRESULT result = disk_read_without_streaming_first(
	    SD_PORT, (BYTE*)cluster.data, sample->clusters.getElement(cluster.clusterIndex)->sdAddress, numSectors);

#if REPORT_LOAD_TIME
	uint16_t endTime = MTU2.TCNT_0;
	uint16_t duration = endTime - startTime;
	int32_t uSec = timerCountToUS(duration);
	if (uSec > 7000) {
		D_PRINTLN(uSec);
	}
#endif

	// The Cluster got repurposed during the read. Don't go on to convert its data, copy into its neighbours, or
	// mark it as loaded
	if (cluster.type != Cluster::Type::SAMPLE) {
		FREEZE_WITH_ERROR("E207");
		goto getOutEarly;
	}
	if (cluster.sample == nullptr) {
		FREEZE_WITH_ERROR("E208");
		goto getOutEarly;
	}

#if ALPHA_OR_BETA_VERSION
	if (cluster.numReasonsToBeLoaded < minNumReasonsAfter + 1) {
		FREEZE_WITH_ERROR("i038"); // It's +1 because we haven't removed this function's "reason" yet.
	}
#endif

	// If that failed, get out
	if (result != 0u) {
		goto getOutEarly;
	}

	finishLoadingCluster(cluster);

#if ALPHA_OR_BETA_VERSION
	if (cluster.numReasonsToBeLoaded < minNumReasonsAfter + 1) {
		FREEZE_WITH_ERROR("i040"); // It's +1 because we haven't removed this function's "reason" yet.
	}
#endif

	clusterBeingLoaded = NULL;
	removeReasonFromCluster(cluster, "E034");

#if ALPHA_OR_BETA_VERSION
	if (cluster.numReasonsToBeLoaded < minNumReasonsAfter) {
		FREEZE_WITH_ERROR("i037");
	}
	if (cluster.sample->clusters.getElement(cluster.clusterIndex)->cluster != &cluster) {
		FREEZE_WITH_ERROR("E438");
	}
#endif

	return true;
}

void AudioFileManager::finishLoadingCluster(Cluster& cluster) {
	Sample* sample = cluster.sample;
	int32_t clusterIndex = cluster.clusterIndex;

	cluster.convertDataIfNecessary();

	int32_t misalignment = sample->audioDataStartPosBytes & 0b11;

	// Give extra bytes to previous Cluster
	if (clusterIndex > 0) {
		Cluster* prevCluster = sample->clusters.getElement(cluster.clusterIndex - 1)->cluster;

		if (prevCluster && prevCluster->loaded) {

			// We first copy our first 7 bytes from here to the end of the prev Cluster...
			memcpy(&prevCluster->data[Cluster::size], cluster.data, 7);

			// If 24-bit wrong-endian data...
			if (sample->rawDataFormat == RawDataFormat::ENDIANNESS_WRONG_24) {

				// If we hadn't previously written the "extra" bytes to the end of the prev Cluster and converted
				// them, do so now...
				if (!prevCluster->extraBytesAtEndConverted) {

					uint32_t bytesBeforeStartOfCluster = clusterIndex * Cluster::size - sample->audioDataStartPosBytes;
					int32_t bytesUnconvertedBeforeCluster = bytesBeforeStartOfCluster % 3;
					if (bytesUnconvertedBeforeCluster) {

						// There'll be one word in there which hasn't yet been converted. Do it now. (We've probably
						// just copied over the next one and a bit, which already was converted)
						int32_t startPos = Cluster::size - bytesUnconvertedBeforeCluster;
						uint8_t* thisNumber = (uint8_t*)&prevCluster->data[startPos];

						uint8_t temp = thisNumber[0];
						thisNumber[0] = thisNumber[2];
						thisNumber[2] = temp;

						// And now, copy 2 bytes back to this Cluster (that's the maximum that the float could have
						// been overhanging the boundary)
						memcpy(cluster.data, &prevCluster->data[Cluster::size], 2);
					}

					prevCluster->extraBytesAtEndConverted = true;
				}
			}

			// Or, all other types of raw data conversion
			else if (sample->rawDataFormat != RawDataFormat::NATIVE) {

				// If we haven't previously written the "extra" bytes to the end of the prev Cluster and converted
				// them, do so now...
				if (!prevCluster->extraBytesAtEndConverted) {

					// If misaligned from the 4-byte boundary
					if (misalignment) {

						// There'll be one word in there which hasn't yet been converted. Do it now. (We've probably
						// also just moved over the next one too, which already was converted)
						int32_t startPos = Cluster::size - 4 + misalignment;
						auto& thisNumber = reinterpret_cast<int32_t&>(prevCluster->data[startPos]);
						thisNumber = sample->convertToNative(thisNumber);

						// And now, copy 3 bytes back to this Cluster (that's the maximum that the float could have
						// been overhanging the boundary)
						memcpy(cluster.data, &prevCluster->data[Cluster::size], 3);
					}

					prevCluster->extraBytesAtEndConverted = true;
				}
			}

			cluster.extraBytesAtStartConverted = true;
		}
	}

	// Grab extra bytes from next Cluster
	if (clusterIndex < sample->clusters.getNumElements() - 1) {
		Cluster* nextCluster = sample->clusters.getElement(cluster.clusterIndex + 1)->cluster;

		if (nextCluster && nextCluster->loaded) {

			// If 24-bit wrong-endian data...
			if (sample->rawDataFormat == RawDataFormat::ENDIANNESS_WRONG_24) {

				uint32_t bytesBeforeStartOfNextCluster =
				    (clusterIndex + 1) * Cluster::size - sample->audioDataStartPosBytes;
				int32_t bytesUnconvertedBeforeNextCluster = bytesBeforeStartOfNextCluster % 3;

				// If one word missed conversion...
				if (bytesUnconvertedBeforeNextCluster) {

					// If we had't previously converted the first couple of bytes of the next Cluster...
					if (!nextCluster->extraBytesAtStartConverted) {

						// We first copy the next Cluster first 7 bytes to the end of this Cluster
						memcpy(&cluster.data[Cluster::size], nextCluster->data, 7);
					}

					// Or, if we *had* previously converted the first bytes of the next Cluster...
					else {

						// Grab the unconverted bytes back from where we backed them up to
						memcpy(&cluster.data[Cluster::size], nextCluster->firstThreeBytesPreDataConversion, 2);
					}

					// There'll be one word in there which hasn't yet been converted. Do it now. (We've probably
					// just copied over the next one and a bit, which already was converted)
					uint8_t* thisNumber = (uint8_t*)&cluster.data[Cluster::size - bytesUnconvertedBeforeNextCluster];

					uint8_t temp = thisNumber[0];
					thisNumber[0] = thisNumber[2];
					thisNumber[2] = temp;

					// If we had't previously converted the first couple of bytes of the next Cluster, do so now...
					if (!nextCluster->extraBytesAtStartConverted) {
						nextCluster->extraBytesAtStartConverted = true;

						// And now, copy 2 bytes back to the next Cluster (that's the maximum that the 24-bit
						// int32_t could have been overhanging the boundary)
						memcpy(nextCluster->data, &cluster.data[Cluster::size], 2);
					}

					// Or, if we *had* previously converted the first bytes of the next Cluster...
					else {
						goto copy7ToMe;
					}
				}

				// Or if no words missed conversion
				else {
					goto copy7ToMe;
				}
			}

			// Or, all other types of raw data conversion
			else if (sample->rawDataFormat != RawDataFormat::NATIVE) {

				// If one word missed conversion...
				if (misalignment) {
					int32_t startPos = Cluster::size - 4 + misalignment;
					auto& thisNumber = reinterpret_cast<int32_t&>(cluster.data[startPos]);

					// If we had't previously converted the first couple of bytes of the next Cluster, do so now...
					if (!nextCluster->extraBytesAtStartConverted) {

						// We first copy the next Cluster first 7 bytes to the end of this Cluster
						memcpy(&cluster.data[Cluster::size], nextCluster->data, 7);

						// There'll be one word in there which hasn't yet been converted from float. Do it now
						thisNumber = sample->convertToNative(thisNumber);

						// And now, copy 3 bytes back to the next Cluster (that's the maximum that the float could
						// have been overhanging the boundary)
						memcpy(nextCluster->data, &cluster.data[Cluster::size], 3);

						nextCluster->extraBytesAtStartConverted = true;
					}

					// Or, if we *had* previously converted the first bytes of the next Cluster...
					else {

						// Grab the unconverted bytes back from where we backed them up to
						memcpy(&cluster.data[Cluster::size], nextCluster->firstThreeBytesPreDataConversion, 3);

						// There'll be one word in there which hasn't yet been converted from float. Do it now
						thisNumber = sample->convertToNative(thisNumber);

						// And now just copy the converted-from-float first bytes from the next Cluster to the end
						// of this one
						goto copy7ToMe;
					}
				}
				else {
					goto copy7ToMe;
				}
			}

			else {
copy7ToMe:
				// We copy the next Cluster's first 7 bytes to the end of this Cluster
				memcpy(&cluster.data[Cluster::size], nextCluster->data, 7);
			}

			cluster.extraBytesAtEndConverted = true;
		}
	}

	cluster.loaded = true;
}

// Only needs calling a couple times per second. Must be called outside of the audio / SD-reading routine
// Call this repeatedly so SD card is re-initialized on re-insert before we actually urgently need audio from it
void AudioFileManager::slowRoutine() {

	// If we know the card's been ejected...
	if (cardEjected && !sdRoutineLock) {
		Error error = StorageManager::initSD();
		if (error == Error::NONE) {
			cardEjected = false;
		}
	}

	// NOTE: (Kate) There was dead code here referencing things that no longer
	// exist (NUM_LOADED_SAMPLE_CHUNK_ALLOCATION_QUEUES, availableClusterQueues)
	// It has been removed.
	// see
	// https://github.com/SynthstromAudible/DelugeFirmware/blob/866a71d0394e259a5b3db9d4fde605511bd1c67d/src/deluge/storage/audio/audio_file_manager.cpp#L1238
	// for a copy if ever needed

	// Even if no waveform is being rendered any more, don't sit on Clusters it enqueued once they've loaded
	waveformRenderer.releaseFinishedLoads();
	releaseUnloadablePrefetches();
}

void AudioFileManager::loadAnyEnqueuedClusters(bool mayProcessUserActionsBetween) {
	// Finishing Clusters off swaps bytes with their neighbours, which the audio routine may be reading
	if (AudioEngine::audioRoutineLocked) {
		return;
	}
	if (sdRoutineLock) {
		// We're inside routineForSD() or similar, where audio only gets rendered between our calls. Finishing off lots
		// of Clusters in there starves it, so leave it to the loading task.
		return;
	}

	finishClusterReads();

	// We now have an opportunity, since we're not reading the card, to process any pending user actions like undo /
	// redo.
	if (mayProcessUserActionsBetween) {
		playbackHandler.slowRoutine();
	}

	// If something else is using the card, it's paused the SD interrupt's reading anyway
	if (currentlyAccessingCard || cardEjected || cardDisabled) {
		return;
	}
	if (!StorageManager::checkSDInitialized()) {
		return; // In case the card somehow died
	}

	sd_async_check_timeout();
	sd_async_recover(); // If the last read failed
	sd_async_kick();
}

bool AudioFileManager::nextClusterRead(SdAsyncRead& read, const InterruptsDisabled& guard) {
	// Don't get further ahead of finishClusterReads() than it has room for
	while (numClusterReads() < kMaxClusterReads) {
		std::optional<qcluster> next = loadingQueue.popForLoading(guard);
		if (!next.has_value()) {
			return false;
		}
		auto [priority, cluster] = *next;
		clusterBeingRead_ = cluster;
		priorityBeingRead_ = priority;

		int32_t numSectors = numSectorsToRead(*cluster);
		if (numSectors == 0) {
			clusterReadDone(SD_ERR, guard);
			continue;
		}

		read = {
		    .buff = reinterpret_cast<unsigned char*>(cluster->data),
		    .sector = cluster->sample->clusters.getElement(cluster->clusterIndex)->sdAddress,
		    .count = numSectors,
		    .user = nullptr,
		};
		return true;
	}
	return false;
}

void AudioFileManager::clusterReadDone(int error, const InterruptsDisabled&) {
	clusterReads_[clusterReadsEnd_ % kMaxClusterReads] = {
	    .cluster = clusterBeingRead_,
	    .priority = priorityBeingRead_,
	    .error = error,
	};
	clusterReadsEnd_ = clusterReadsEnd_ + 1;
	clusterBeingRead_ = nullptr;
}

bool AudioFileManager::isClusterBeingRead(Cluster const* cluster, const InterruptsDisabled&) const {
	if (clusterBeingRead_ == cluster) {
		return true;
	}
	for (size_t i = clusterReadsStart_; i != clusterReadsEnd_; i++) {
		if (clusterReads_[i % kMaxClusterReads].cluster == cluster) {
			return true;
		}
	}
	return false;
}

void AudioFileManager::forgetClusterRead(Cluster const* cluster) {
	while (true) {
		{
			CriticalSectionGuard guard;
			for (size_t i = clusterReadsStart_; i != clusterReadsEnd_; i++) {
				ClusterRead& read = clusterReads_[i % kMaxClusterReads];
				if (read.cluster == cluster) {
					read.cluster = nullptr;
				}
			}
			if (clusterBeingRead_ != cluster) {
				return;
			}
		}
		// DMA's writing into it right now. That won't take long, then it'll be in clusterReads_ next time round.
		sd_async_check_timeout();
	}
}

void AudioFileManager::finishClusterReads() {
	while (true) {
		ClusterRead read{};
		{
			CriticalSectionGuard guard;
			if (numClusterReads() == 0) {
				return;
			}
			read = clusterReads_[clusterReadsStart_ % kMaxClusterReads];
			clusterReadsStart_ = clusterReadsStart_ + 1;
		}
		if (read.cluster != nullptr) {
			finishClusterRead(*read.cluster, read.error);
		}
	}
}

void AudioFileManager::finishClusterRead(Cluster& cluster, int32_t error) {
	bool unloadable = cluster.unloadable || cluster.sample->unloadable;

	// Converting the data (finishLoadingCluster()) runs the audio routine, which can add and drop reasons on this
	// Cluster. If its last reason went then, removeReasonFromCluster() would make it stealable while it's still being
	// converted. So hold a reason of our own meanwhile, as loadCluster() does.

	// Its last reason was removed while it was being read, and removeReasonFromCluster() left it to us
	if (cluster.numReasonsToBeLoaded <= 0) {
		if (error == SD_OK && !unloadable) {
			cluster.addReason();
			finishLoadingCluster(cluster);
			cluster.numReasonsToBeLoaded--; // Ours. Not through removeReasonFromCluster(): we file it away below
			if (cluster.numReasonsToBeLoaded > 0) {
				return; // Something wanted it while it was converting, and holds it now
			}
		}
		recycleUnwantedCluster(cluster);
		return;
	}

	// Leave it unloaded, as Sample::markAsUnloadable() does for ones still in the queue
	if (unloadable) {
		return;
	}

	if (error != SD_OK) {
		D_PRINTLN("load Cluster fail  %d", error);

		// There are still "reasons" waiting for this Cluster to become loaded, so we need to put it back in the
		// loading queue. Presumably the card got ejected, so it won't actually get loaded til it's re-inserted.
		CriticalSectionGuard guard;
		// TODO: If that fails, it'll just get awkwardly forgotten about
		loadingQueue.enqueueCluster(cluster, ClusterPriority::kRetryAfterCardError, guard);
		return;
	}

	cluster.addReason();
	finishLoadingCluster(cluster);
	removeReasonFromCluster(cluster, "E463");
}

void AudioFileManager::recycleUnwantedCluster(Cluster& cluster) {
	if (cluster.loaded) {
		// It contains data we may want at some future point, so file it away
		GeneralMemoryAllocator::get().putStealableInAppropriateQueue(&cluster);
	}
	else {
		// It contains nothing, so completely recycle it
		cluster.sample->clusters.getElement(cluster.clusterIndex)->cluster = nullptr;
		delete &cluster;
	}
}

bool AudioFileManager::loadEnqueuedClusterNow(Cluster& cluster) {
	if (currentlyAccessingCard || clusterBeingLoaded != nullptr || AudioEngine::audioRoutineLocked) {
		return false;
	}

	std::optional<Priority> priority;
	bool beingRead = false;
	{
		CriticalSectionGuard guard;
		priority = loadingQueue.take(&cluster, guard);
		beingRead = !priority.has_value() && isClusterBeingRead(&cluster, guard);
	}

	// If the SD interrupt has already got to it, it won't be long
	if (beingRead) {
		while (true) {
			{
				CriticalSectionGuard guard;
				if (clusterBeingRead_ != &cluster) {
					break;
				}
			}
			sd_async_check_timeout();
		}
		finishClusterReads();
		return cluster.loaded;
	}

	// If it's not in the queue, it's not for us to load - e.g. a SampleRecorder may be writing into it
	if (!priority.has_value()) {
		return false;
	}

	allowSomeUserActionsEvenWhenInCardRoutine = true; // Sorry!!
	bool success = loadCluster(cluster, 1);
	allowSomeUserActionsEvenWhenInCardRoutine = false;

	// The caller's reason means it can't have been let go of meanwhile, so it's safe to put back
	if (!success) {
		CriticalSectionGuard guard;
		loadingQueue.enqueueCluster(cluster, *priority, guard);
	}
	return success;
}

void AudioFileManager::removeReasonFromCluster(Cluster& cluster, char const* errorCode, bool deletingSong) {
	cluster.numReasonsToBeLoaded--;

	if (&cluster == clusterBeingLoaded && cluster.numReasonsToBeLoaded < minNumReasonsForClusterBeingLoaded) {
		FREEZE_WITH_ERROR("E041"); // Sven got this!
	}

	// If it's now zero, it's become available
	if (cluster.numReasonsToBeLoaded == 0) {

		// Bug hunting
		if (ALPHA_OR_BETA_VERSION && cluster.numReasonsHeldBySampleRecorder) {
			FREEZE_WITH_ERROR("E364");
		}

		// A loaded Cluster can't be in the load queue or being read: it's only marked loaded after its read has
		// finished and been retired. So most of the time there's nothing to search for with interrupts off
		if (cluster.loaded && !deletingSong) {
			GeneralMemoryAllocator::get().putStealableInAppropriateQueue(&cluster);
			return;
		}

		// If it's still in the load queue, remove it from there. (We know that loadCluster() isn't loading it right
		// now because that would have added a "reason", so we wouldn't be here. But the SD interrupt might be reading
		// it.) also do this on song swap
		bool erased = false;
		bool beingRead = false;
		{
			CriticalSectionGuard guard;
			erased = loadingQueue.erase(&cluster, guard);
			beingRead = !erased && isClusterBeingRead(&cluster, guard);
		}

		if (erased || deletingSong) {
			// Tell its Cluster to forget it exists
			cluster.sample->clusters.getElement(cluster.clusterIndex)->cluster = NULL;

			delete &cluster; // It contains nothing, so completely recycle it
		}

		// DMA may still be writing into it, so it can't be stolen yet. finishClusterRead() will file it away.
		else if (beingRead) {}

		else {
			// It contains data we may want at some future point, so file it away
			GeneralMemoryAllocator::get().putStealableInAppropriateQueue(&cluster);
		}

		//*cluster->getAnyReasonsPointer() = ANY_REASONS_NO;
	}

	else if (cluster.numReasonsToBeLoaded < 0) {
#if ALPHA_OR_BETA_VERSION
		if (cluster.sample != nullptr) { // "Should" always be true...
			D_PRINTLN("reason remains on cluster of sample:  %d", cluster.sample->filePath.get());
		}
		FREEZE_WITH_ERROR(errorCode);
#else
		display->displayPopup(errorCode); // For non testers, just display the error code without freezing
		cluster.numReasonsToBeLoaded = 0; // Save it from crashing or anything
#endif
	}
}

bool AudioFileManager::prefetchCluster(Sample* sample, int32_t clusterIndex) {
	if (sample->unloadable) {
		return true;
	}

	SampleCluster* sampleCluster = sample->clusters.getElement(clusterIndex);
	Cluster const* existing = sampleCluster->cluster;
	if (existing != nullptr
	    && std::ranges::any_of(prefetches_.begin(), prefetches_.begin() + numPrefetches_,
	                           [existing](const Prefetch& prefetch) { return prefetch.cluster == existing; })) {
		return true;
	}

	// If we're full, make room by letting go of the oldest one that's loaded. It just goes back to being cached, so
	// if it's wanted again before it's stolen, it won't need reloading. But don't let go of unloaded ones - they'd be
	// taken out of the loading queue and deleted, and with lots of AudioClips we'd keep doing that and never load
	// anything.
	if (numPrefetches_ == kMaxPrefetches) {
		auto oldestLoaded =
		    std::ranges::find_if(prefetches_, [](const Prefetch& prefetch) { return prefetch.cluster->loaded; });
		if (oldestLoaded == prefetches_.end()) {
			return false;
		}
		releasePrefetch(oldestLoaded - prefetches_.begin());
	}

	// If it already exists, this just adds a reason, so it can no longer be stolen. Otherwise it enqueues it behind
	// anything that's actually needed.
	Error error;
	Cluster* cluster =
	    sampleCluster->getCluster(sample, clusterIndex, CLUSTER_ENQUEUE, ClusterPriority::kSpeculative, &error);
	// Nothing's waiting on it yet, so if we can't get it now, playback will just ask again when it gets there
	if (error != Error::NONE || cluster == nullptr) {
		D_PRINTLN("prefetch failed for index:  %d  error:  %d", clusterIndex, util::to_underlying(error));
		return false;
	}

	sample->addReason();
	prefetches_[numPrefetches_++] = {cluster, sample};
	prefetchGeneration_++;
	return true;
}

void AudioFileManager::releasePrefetch(size_t i) {
	Prefetch prefetch = prefetches_[i];
	std::move(prefetches_.begin() + i + 1, prefetches_.begin() + numPrefetches_, prefetches_.begin() + i);
	numPrefetches_--;
	prefetchGeneration_++;

	removeReasonFromCluster(*prefetch.cluster, "4461");
	prefetch.sample->removeReason("4461");
}

void AudioFileManager::releasePrefetchesIf(auto shouldRelease) {
	for (size_t i = 0; i < numPrefetches_;) {
		if (shouldRelease(prefetches_[i])) {
			releasePrefetch(i);
		}
		else {
			i++;
		}
	}
}

void AudioFileManager::claimPrefetch(Cluster const* cluster) {
	releasePrefetchesIf([cluster](const Prefetch& prefetch) { return prefetch.cluster == cluster; });
}

void AudioFileManager::releasePrefetchesForSample(Sample const* sample) {
	releasePrefetchesIf([sample](const Prefetch& prefetch) { return prefetch.sample == sample; });
}

void AudioFileManager::releaseUnloadablePrefetches() {
	// They've been taken out of the loading queue, so would otherwise be held until everything's cleared
	releasePrefetchesIf([this](const Prefetch& prefetch) {
		return prefetch.cluster != clusterBeingLoaded && (prefetch.cluster->unloadable || prefetch.sample->unloadable);
	});
}

void AudioFileManager::releaseAllPrefetches() {
	while (numPrefetches_ > 0) {
		releasePrefetch(numPrefetches_ - 1);
	}
}

bool AudioFileManager::loadingQueueHasAnySampleStarts() {
	CriticalSectionGuard guard;
	if (clusterBeingRead_ != nullptr && priorityBeingRead_ == ClusterPriority::kSampleStart) {
		return true;
	}
	for (size_t i = clusterReadsStart_; i != clusterReadsEnd_; i++) {
		const ClusterRead& read = clusterReads_[i % kMaxClusterReads];
		if (read.cluster != nullptr && read.priority == ClusterPriority::kSampleStart) {
			return true;
		}
	}
	return loadingQueue.hasAnyWithPriority(ClusterPriority::kSampleStart, guard);
}

bool AudioFileManager::hasClusterLoadsPending() {
	return !loadingQueue.empty() || clusterBeingRead_ != nullptr || numClusterReads() > 0;
}

// Caller must also set alternateAudioFileLoadPath.
void AudioFileManager::thingBeginningLoading(ThingType newThingType) {
	alternateLoadDirStatus = AlternateLoadDirStatus::MIGHT_EXIST;
	thingTypeBeingLoaded = newThingType;
}

void AudioFileManager::thingFinishedLoading() {
	alternateAudioFileLoadPath.clear();
	alternateLoadDirStatus = AlternateLoadDirStatus::NONE_SET;
	thingTypeBeingLoaded = ThingType::NONE;
}
