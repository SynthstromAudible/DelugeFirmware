/// @file
/// @brief Where the platform owns the event stream (the device), channels register nowhere.

module deluge.base.log;
import std;

namespace deluge::log {

void register_channel(std::string_view /*name*/, std::atomic<std::uint8_t>& /*level*/) {
}

} // namespace deluge::log
