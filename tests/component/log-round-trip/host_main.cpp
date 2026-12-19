// The round trip's host half: the fixture's records, captured, one JSON object per line.
#include "fixture.h"

import std;
import deluge.base.log;

int main() {
	deluge::log::Capture capture;
	log_everything();
	for (const auto& record : capture.records()) {
		std::println("{}", record.json());
	}
}
