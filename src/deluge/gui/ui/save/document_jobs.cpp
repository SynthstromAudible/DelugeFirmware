#include "gui/ui/save/document_jobs.h"

#include "gui/l10n/l10n.h"
#include "gui/ui/save/save_ui.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "storage/storage_manager.h"
#include "util/string.h"

#include <string>

namespace deluge::gui::save {

namespace {

/// @brief Whether another instrument in the song holds the slot @p request names: SAME NAME is shown, and the save is
///        refused. Otherwise a hibernating instrument holding it is dropped, so the saved one alone has it.
[[nodiscard]] bool slot_free(OutputType type, const deluge::storage::SaveRequest& request) {
	if (currentSong->getInstrumentFromPresetSlot(type, 0, 0, request.enteredText.c_str(), request.dirPath.c_str(),
	                                             false)
	    != nullptr) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_SAME_NAME));
		display->removeWorkingAnimation();
		return false;
	}
	currentSong->deleteHibernatingInstrumentWithSlot(type, request.enteredText.c_str());
	return true;
}

/// @brief The end of a preset's save once its document is on the card.
void preset_saved() {
	display->removeWorkingAnimation();
	display->consoleText(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PRESET_SAVED));
}

} // namespace

bool serialize(const DocumentJob& job) {
	// The shared serialiser: the model's writers take none and reach it themselves.
	switch (job.kind) {
	case DocumentKind::Legacy:
		return job.legacy != nullptr && job.legacy->serializeForSave(smSerializer);
	case DocumentKind::InstrumentPreset:
		if (job.instrument == nullptr) {
			return false;
		}
		job.instrument->writeToFile(job.clip, currentSong);
		return true;
	case DocumentKind::KitRow:
		if (job.drum == nullptr) {
			return false;
		}
		job.drum->writeToFileAsInstrument(false, job.params);
		return true;
	}
	return false;
}

bool before_write(const DocumentJob& job, const deluge::storage::SaveRequest& request) {
	switch (job.kind) {
	case DocumentKind::Legacy:
		return job.legacy != nullptr && job.legacy->beforeStagedWrite(request);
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
	switch (job.kind) {
	case DocumentKind::Legacy:
		if (job.legacy != nullptr) {
			job.legacy->afterStagedSave(request);
		}
		return;
	case DocumentKind::InstrumentPreset:
		if (job.instrument != nullptr) {
			deluge::edits::trackSettingFor(*job.instrument, "name",
			                               deluge::serialization::Value::makeScalar(std::string{request.enteredText}));
			job.instrument->setDirPath(request.dirPath);
			job.instrument->mightExistOnCard = true;
		}
		preset_saved();
		return;
	case DocumentKind::KitRow:
		if (job.drum != nullptr) {
			deluge::edits::laneSettingFor(*job.drum, "name",
			                              deluge::serialization::Value::makeScalar(std::string{request.enteredText}));
			job.drum->path = request.dirPath;
		}
		preset_saved();
		return;
	}
}

const char* verify_tail(const DocumentJob& job) {
	switch (job.kind) {
	case DocumentKind::Legacy:
		return job.legacy != nullptr ? job.legacy->verifyTailForSave() : nullptr;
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

} // namespace deluge::gui::save
