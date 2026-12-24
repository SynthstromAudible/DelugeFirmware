#pragma once

/// @file
/// @brief A sample resident in the audio file manager for a scope, as a take the recorder leaves in memory.

#include "memory/heaps.h"
#include "model/sample/sample.h"
#include "storage/audio/audio_file_manager.h"

#include <cstdint>

namespace deluge::ui::scenes::spec {

/// @brief A sample resident at @p path for the scope, as a take the recorder leaves in memory.
struct Resident {
	Sample* sample;
	explicit Resident(const char* path) : sample{new (deluge::memory::alloc_external(sizeof(Sample), 16)) Sample} {
		audioFileManager.adoptAudioFileObject(sample);
		sample->addReason();
		sample->filePath = path;
		sample->numChannels = 1;
		sample->byteDepth = 3;
		sample->lengthInSamples = 44100;
		sample->audioDataLengthBytes = 44100 * 3;
		(void)audioFileManager.audioFiles.insertElement(sample);
	}
	~Resident() {
		const int32_t i = audioFileManager.audioFiles.searchForExactObject(sample);
		if (i >= 0) {
			audioFileManager.audioFiles.erase(audioFileManager.audioFiles.begin() + i);
		}
		sample->removeReason("RSDT");
		if (sample->leaseCount() == 0) { // a holder that still has it lets go of it later
			sample->~Sample();
			deluge::memory::dealloc(sample);
		}
	}
	Resident(const Resident&) = delete;
	Resident& operator=(const Resident&) = delete;
	Resident(Resident&&) = delete;
	Resident& operator=(Resident&&) = delete;
};

} // namespace deluge::ui::scenes::spec
