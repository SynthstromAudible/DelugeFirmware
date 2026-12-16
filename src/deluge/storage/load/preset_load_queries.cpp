#include "storage/load/preset_load_queries.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "model/instrument/instrument.h"

namespace deluge::gui {

bool isOnOutputList(const Instrument* instrument, const Output* list) {
	for (; list != nullptr; list = list->next) {
		if (list == instrument) {
			return true;
		}
	}
	return false;
}

bool rootShowsAuditionPads() {
	return getRootUI()->toClipMinder() != nullptr;
}

} // namespace deluge::gui
