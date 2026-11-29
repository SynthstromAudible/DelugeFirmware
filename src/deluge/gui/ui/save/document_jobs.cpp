#include "gui/ui/save/document_jobs.h"

#include "gui/ui/save/save_ui.h"
#include "storage/storage_manager.h"

namespace deluge::gui::save {

bool serialize(const DocumentJob& job) {
	switch (job.kind) {
	case DocumentKind::Legacy:
		return job.legacy != nullptr && job.legacy->serializeForSave(smSerializer);
	case DocumentKind::InstrumentPreset:
	case DocumentKind::KitRow:
		return false;
	}
	return false;
}

bool before_write(const DocumentJob& job, const deluge::storage::SaveRequest& request) {
	switch (job.kind) {
	case DocumentKind::Legacy:
		return job.legacy != nullptr && job.legacy->beforeStagedWrite(request);
	case DocumentKind::InstrumentPreset:
	case DocumentKind::KitRow:
		return false;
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
	case DocumentKind::KitRow:
		return;
	}
}

const char* verify_tail(const DocumentJob& job) {
	switch (job.kind) {
	case DocumentKind::Legacy:
		return job.legacy != nullptr ? job.legacy->verifyTailForSave() : nullptr;
	case DocumentKind::InstrumentPreset:
	case DocumentKind::KitRow:
		return nullptr;
	}
	return nullptr;
}

} // namespace deluge::gui::save
