#pragma once

/// @file
/// @brief The presets `tests/fixtures/card-preset-load.card`'s specs browse, written through the document saver so
///        each is in the format the loader reads.

#include "definitions_cxx.hpp"
#include "model/song/song.h"
#include "storage/save_dispatch.h"
#include "support/song_fixture.h"

#include "model/model_stack.h"
#include "model/output.h"
#include "processing/sound/sound_drum.h"
#include "storage/save/document_jobs.h"
#include "storage/save/document_saver.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <string>

namespace deluge::ui::scenes::spec {

/// @brief Make @p f's clip its instrument's active clip, as a track's clip always is in a song the app made.
inline void activate(SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
}

/// @brief A save's ending, which writing a fixture preset has no use for.
inline void ignore_save_event(deluge::storage::save::DocumentSaveEvent /*event*/,
                              const deluge::storage::SaveRequest& /*request*/) {
}

/// @brief Save @p f's instrument as `<dir>/<name>.XML` unless the card has it already.
inline void write_preset(SongFixture& f, OutputType type, const std::string& dir, const std::string& name) {
	const std::string path = dir + "/" + name + ".XML";
	if (StorageManager::fileExists(path.c_str()).value_or(false)) {
		return;
	}
	const deluge::storage::SaveRequest request{
	    .mayOverwrite = false, .collectingSamples = false, .filePath = path, .enteredText = name, .dirPath = dir};
	const deluge::storage::save::DocumentJob job{.kind = deluge::storage::save::DocumentKind::InstrumentPreset,
	                                             .output_type = type,
	                                             .instrument = f.instrument,
	                                             .clip = f.clip};
	if (deluge::storage::save::documentSaver.beginSave(request, job, &ignore_save_event)) {
		for (int32_t i = 0; i < 10000 && deluge::storage::save::documentSaver.inFlight(); ++i) {
			deluge::storage::save::documentSaver.routine();
		}
	}
}

/// @brief Write every preset the load browser's specs browse, once: SYNT000, SYNT001, SYNT002, BASS, BASS_2 and
///        LEADS/LEAD1 in SYNTHS, KIT000 and KIT001 in KITS, MIDI000 and MIDI001 in MIDI.
inline void write_load_presets() {
	Song* const saved = currentSong;
	{
		SongFixture synth = make_synth_song();
		for (const char* name : {"SYNT000", "SYNT001", "SYNT002", "BASS", "BASS_2"}) {
			write_preset(synth, OutputType::SYNTH, "SYNTHS", name);
		}
		write_preset(synth, OutputType::SYNTH, "SYNTHS/LEADS", "LEAD1");
	}
	{
		SongFixture kit = make_kit_song();
		(void)add_drum<SoundDrum>(kit);
		write_preset(kit, OutputType::KIT, "KITS", "KIT000");
		write_preset(kit, OutputType::KIT, "KITS", "KIT001");
	}
	{
		SongFixture midi = make_midi_song();
		write_preset(midi, OutputType::MIDI_OUT, "MIDI", "MIDI000");
		write_preset(midi, OutputType::MIDI_OUT, "MIDI", "MIDI001");
	}
	make_current(saved);
}

} // namespace deluge::ui::scenes::spec
