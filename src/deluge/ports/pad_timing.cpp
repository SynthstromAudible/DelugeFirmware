#include "ports/pad_timing.h"

import std.compat;

namespace deluge::ports::pad_timing {

namespace {

deluge::app::PadTiming*& slot() {
	static deluge::app::PadTiming* timing = nullptr;
	return timing;
}

} // namespace

void install(deluge::app::PadTiming* timing) {
	slot() = timing;
}

deluge::app::PadTiming* installed() {
	return slot();
}

} // namespace deluge::ports::pad_timing
