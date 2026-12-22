#include "gui/ui/threshold_readout.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "hid/display/display.h"
#include "model/song/song.h"
#include "util/misc.h"

#include <etl/string.h>

import std.compat;

namespace deluge::gui::ui::threshold_readout {
namespace {

/// The readout's token, for `up`.
deluge::base::notify::PopupToken token = 0;

/// @brief Show @p song's mode: "Threshold: <mode>".
void show(const Song& song) {
	using deluge::l10n::String;
	etl::string<40> text;
	text.append("Threshold: ");
	switch (song.thresholdRecordingMode) {
	case ThresholdRecordingMode::OFF:
		text.append(deluge::l10n::get(String::STRING_FOR_DISABLED));
		break;
	case ThresholdRecordingMode::LOW:
		text.append(deluge::l10n::get(String::STRING_FOR_LOW));
		break;
	case ThresholdRecordingMode::MEDIUM:
		text.append(deluge::l10n::get(String::STRING_FOR_MEDIUM));
		break;
	case ThresholdRecordingMode::HIGH:
		text.append(deluge::l10n::get(String::STRING_FOR_HIGH));
		break;
	default:
		break;
	}
	token = deluge::base::notify::notice_popup(text.c_str(), static_cast<uint8_t>(PopupType::THRESHOLD_RECORDING_MODE),
	                                           true);
}

} // namespace

void turn(Song& song, int8_t offset) {
	// A turn edits the mode only when the mode is already on show.
	if (up()) {
		int8_t mode = util::to_underlying(song.thresholdRecordingMode);
		if (offset < 0) {
			mode = std::clamp(int8_t(mode + offset), kFirstThresholdRecordingMode, mode);
		}
		else if (offset > 0) {
			mode = std::clamp(int8_t(mode + offset), mode, kLastThresholdRecordingMode);
		}
		song.thresholdRecordingMode = static_cast<ThresholdRecordingMode>(mode);
	}
	show(song);
}

bool up() {
	return deluge::base::notify::popup_up(token);
}

} // namespace deluge::gui::ui::threshold_readout
