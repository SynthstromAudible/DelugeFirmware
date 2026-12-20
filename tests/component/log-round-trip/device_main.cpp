// The round trip's device half: device-form records, and frames written to standard output as the device's ring
// writes them (Δt 0), for deluge-events to decode.
#include "fixture.h"
#include "libdeluge/trace.h"

#include <unistd.h>

import std;

extern "C" void deluge_trace_emit(const std::uint8_t* body, std::size_t length) DELUGE_NOEXCEPT {
	std::size_t site_len = 0;
	while (site_len < length && (body[site_len] & 0x80) != 0) {
		++site_len;
	}
	++site_len;
	std::vector<std::uint8_t> frame;
	frame.push_back(static_cast<std::uint8_t>(length + 1));
	frame.insert(frame.end(), body, body + site_len);
	frame.push_back(0);
	frame.insert(frame.end(), body + site_len, body + length);
	static_cast<void>(::write(1, frame.data(), frame.size()));
}

extern "C" std::uint64_t deluge_trace_now() DELUGE_NOEXCEPT {
	return 0;
}

int main() {
	log_everything();
}
