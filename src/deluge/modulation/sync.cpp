#include "modulation/sync.h"
#include "music/note_length.h"
#include "plugin/types/display_mapping.h"

#include <cstdint>
#include <etl/string.h>
#include <utility>

int32_t wrapSwingIntervalSyncLevel(int32_t value) {
	return deluge::plugin::wrap_swing_interval(value);
}

SyncType syncValueToSyncType(int32_t value) {
	if (value < std::to_underlying(SYNC_TYPE_TRIPLET)) {
		return SYNC_TYPE_EVEN;
	}
	else if (value < std::to_underlying(SYNC_TYPE_DOTTED)) {
		return SYNC_TYPE_TRIPLET;
	}
	else {
		return SYNC_TYPE_DOTTED;
	}
}

SyncLevel syncValueToSyncLevel(int32_t option) {
	if (option < std::to_underlying(SYNC_TYPE_TRIPLET)) {
		return static_cast<SyncLevel>(option);
	}
	else if (option < std::to_underlying(SYNC_TYPE_DOTTED)) {
		return static_cast<SyncLevel>(option - std::to_underlying(SYNC_TYPE_TRIPLET) + 1);
	}
	else {
		return static_cast<SyncLevel>(option - std::to_underlying(SYNC_TYPE_DOTTED) + 1);
	}
}

void syncValueToString(uint32_t value, etl::istring& buffer, int32_t tickMagnitude) {
	const auto name =
	    deluge::music::sync_value_name(static_cast<int32_t>(value), tickMagnitude, deluge::music::SyncNameForm::Full);
	buffer.append(name.view().data(), name.view().size());
}
