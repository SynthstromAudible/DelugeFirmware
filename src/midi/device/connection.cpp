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

namespace deluge::midi {

void Connection::attach(const Endpoint& endpoint, std::span<const Cable> cables) {
	detach();
	endpoint_ = &endpoint;
	count_ = static_cast<uint8_t>(std::min<size_t>(cables.size(), kMaxCables));
	std::copy_n(cables.begin(), count_, cables_.begin());
}

void Connection::detach() {
	endpoint_ = nullptr;
	cables_ = {};
	count_ = 0;
}

} // namespace deluge::midi
