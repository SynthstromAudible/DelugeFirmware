/// @file
/// @brief Where the platform owns the event stream (the device), channels register nowhere.

module;
#include "deluge_base_events.h"

module deluge.base.log;
import std;

namespace deluge::log {

void register_channel(std::string_view /*name*/, std::atomic<std::uint8_t>& /*level*/) {
}

void register_stat(::DelugeStat& /*stat*/) {
}

} // namespace deluge::log
