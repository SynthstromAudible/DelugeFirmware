/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

module deluge.midi.device;
import std.compat;

import deluge.base.text.number_format;

namespace deluge::midi {

size_t Endpoint::port_count() const {
	const auto made = std::ranges::find_last_if(ports_, [](const Device* d) { return d != nullptr; });
	const size_t ports = made.empty() ? 0 : static_cast<size_t>(made.begin() - ports_.begin()) + 1;
	return std::max(ports, jack_count_);
}

void Endpoint::set_jack_names(std::span<const std::string_view> names) {
	jack_count_ = std::min(names.size(), kMaxPorts);
	for (size_t port = 0; port < kMaxPorts; port++) {
		jacks_[port] = port < jack_count_ ? std::string{names[port]} : std::string{};
	}
}

std::string Endpoint::port_display_name(uint8_t port) const {
	const size_t count = std::max<size_t>(port_count(), 1);
	if (count == 1) {
		return name_;
	}
	if (port < jack_count_ && jacks_named(jack_count_)) {
		const std::string& jack = jacks_[port];
		return starts_with_name(jack) ? jack : joined(jack);
	}
	return joined(deluge::base::text::int_text(port + 1));
}

std::string Endpoint::joined(const std::string& suffix) const {
	return name_.empty() ? suffix : name_ + " " + suffix;
}

bool Endpoint::jacks_named(size_t count) const {
	if (jack_count_ < count) {
		return false;
	}
	const std::span named{jacks_.data(), count};
	for (size_t i = 0; i < count; i++) {
		if (named[i].empty() || std::ranges::count(named, named[i]) > 1) {
			return false;
		}
	}
	return true;
}

bool Endpoint::starts_with_name(std::string_view jack) const {
	return jack.size() >= name_.size() && std::ranges::equal(jack.substr(0, name_.size()), name_, [](char a, char b) {
		       return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
	       });
}

} // namespace deluge::midi
