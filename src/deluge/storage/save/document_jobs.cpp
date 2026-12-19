#include "storage/save/document_jobs.h"
#include "base/error.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"

#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/preset_rebase.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/sound/sound_drum.h"
#include "project/lane_write_scope.h"
#include "serialization/value.h"
#include "storage/load/pattern_io.h"
#include "storage/save_dispatch.h"
#include "storage/storage_manager.h"
#include "util/outcome.h"
#include "util/string.h"

import std;
namespace deluge::storage::save {

namespace {

/// @brief Whether another instrument in the song holds the slot @p request names: SAME NAME is shown, and the save is
///        refused. Otherwise a hibernating instrument holding it is dropped, so the saved one alone has it.
[[nodiscard]] bool slot_free(OutputType type, const deluge::storage::SaveRequest& request) {
	if (currentSong->getInstrumentFromPresetSlot(type, 0, 0, request.enteredText.c_str(), request.dirPath.c_str(),
	                                             false)
	    != nullptr) {
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::SaveNameTaken,
		                       deluge::outcome::document(deluge::base::notify::Document::Instrument));
		return false;
	}
	currentSong->deleteHibernatingInstrumentWithSlot(type, request.enteredText.c_str());
	return true;
}

/// @brief The end of a preset's save once its document is on the card: the values it wrote become its owners'
/// baselines, and a refusal is shown after "preset saved", the file being saved whatever happens to them (#5425's).
void preset_saved(const DocumentJob& job) {
	const Error error = job.written ? deluge::model::rebase_to_preset(*currentSong, *job.written) : Error::NONE;
	deluge::outcome::raise(deluge::base::notify::OutcomeKind::Saved,
	                       deluge::outcome::document(deluge::base::notify::Document::Instrument));
	if (error != Error::NONE) {
		deluge::outcome::failed(error, deluge::base::notify::Where::PresetSave);
	}
}

/// @brief While it lives, the shared serialiser records what @p job's preset writes (save::WrittenValues).
class RecordingWrites {
public:
	explicit RecordingWrites(DocumentJob& job) { smSerializer.setWrittenValues(&job.written.emplace()); }
	~RecordingWrites() { smSerializer.setWrittenValues(nullptr); }
	RecordingWrites(const RecordingWrites&) = delete;
	RecordingWrites& operator=(const RecordingWrites&) = delete;
	RecordingWrites(RecordingWrites&&) = delete;
	RecordingWrites& operator=(RecordingWrites&&) = delete;
};

} // namespace

bool serialize(DocumentJob& job) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a save captures the runtime into the records: no history holds it
	// The shared serialiser: the model's writers take none and reach it themselves.
	switch (job.kind) {
	case DocumentKind::Pattern:
		// The notes the clip view shows.
		deluge::storage::load::pattern_io().write(smSerializer, job.selected_drum_only);
		return true;
	case DocumentKind::MidiDevice:
		if (job.instrument == nullptr || job.instrument->type != OutputType::MIDI_OUT) {
			return false;
		}
		static_cast<MIDIInstrument*>(job.instrument)->writeDeviceDefinitionFile(smSerializer, false);
		return true;
	case DocumentKind::InstrumentPreset:
		if (job.instrument == nullptr) {
			return false;
		}
		{
			const RecordingWrites recording{job};
			job.instrument->writeToFile(job.clip, currentSong);
		}
		return true;
	case DocumentKind::KitRow:
		if (job.drum == nullptr) {
			return false;
		}
		{
			const RecordingWrites recording{job};
			job.drum->writeToFileAsInstrument(false, job.params);
		}
		return true;
	}
	return false;
}

bool before_write(const DocumentJob& job, const deluge::storage::SaveRequest& request) {
	switch (job.kind) {
	case DocumentKind::Pattern:
	case DocumentKind::MidiDevice:
		return true;
	case DocumentKind::InstrumentPreset:
		if (job.instrument == nullptr) {
			return false;
		}
		// The instrument's own slot is its to save over; any other must be free.
		if (deluge::string::caselessEquals(request.enteredText, job.instrument->name)) {
			return true;
		}
		return slot_free(job.output_type, request);
	case DocumentKind::KitRow:
		return job.drum != nullptr && slot_free(job.output_type, request);
	}
	return false;
}

void after_write(const DocumentJob& job, const deluge::storage::SaveRequest& request) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a save names the written file in its owner's record
	switch (job.kind) {
	case DocumentKind::Pattern:
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::Saved,
		                       deluge::outcome::document(deluge::base::notify::Document::Pattern));
		return;
	case DocumentKind::MidiDevice:
		// The track takes the written file as its definition.
		if (job.instrument != nullptr && job.instrument->type == OutputType::MIDI_OUT) {
			deluge::edits::trackSettingFor(*job.instrument, "deviceDefinitionFileName",
			                               deluge::serialization::Value::make_text(std::string{request.filePath}));
		}
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::Saved,
		                       deluge::outcome::document(deluge::base::notify::Document::MidiDevice));
		return;
	case DocumentKind::InstrumentPreset:
		if (job.instrument != nullptr) {
			deluge::edits::trackSettingFor(*job.instrument, "name",
			                               deluge::serialization::Value::make_text(std::string{request.enteredText}));
			job.instrument->setDirPath(request.dirPath);
			job.instrument->mightExistOnCard = true;
		}
		preset_saved(job);
		return;
	case DocumentKind::KitRow:
		if (job.drum != nullptr) {
			deluge::edits::laneSettingFor(*job.drum, "name",
			                              deluge::serialization::Value::make_text(std::string{request.enteredText}));
			job.drum->set_path(request.dirPath);
		}
		preset_saved(job);
		return;
	}
}

const char* verify_tail(const DocumentJob& job) {
	switch (job.kind) {
	case DocumentKind::Pattern:
	case DocumentKind::MidiDevice:
		// Not read back.
		return nullptr;
	case DocumentKind::InstrumentPreset:
		switch (job.output_type) {
		case OutputType::SYNTH:
			return "\n</sound>\n";
		case OutputType::KIT:
			return "\n</kit>\n";
		case OutputType::MIDI_OUT:
			return "\n</midi>\n";
		case OutputType::AUDIO:
		case OutputType::CV:
		case OutputType::NONE:
			return nullptr;
		}
		return nullptr;
	case DocumentKind::KitRow:
		return "\n</sound>\n";
	}
	return nullptr;
}

} // namespace deluge::storage::save
