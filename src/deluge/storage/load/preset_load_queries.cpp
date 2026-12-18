#include "storage/load/preset_load_queries.h"

#include "model/instrument/instrument.h"
#include "model/output.h"

namespace deluge::storage::load {

bool isOnOutputList(const Instrument* instrument, const Output* list) {
	for (; list != nullptr; list = list->next) {
		if (list == instrument) {
			return true;
		}
	}
	return false;
}

} // namespace deluge::storage::load
