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

#pragma once
#pragma once

#include "support/printers/semver_printer.h"

#include <ostream>

import deluge.serialization.version;

/// @file
/// @brief Prints a document's firmware version, and its type, in a failed CppSpec comparison.
///
/// The operators live in the types' own namespace so that argument-dependent lookup finds them from inside CppSpec;
/// see semver_printer.h.

namespace deluge::serialization::version {

/// @brief Prints a firmware type by its name: `Official`, `Community` or `Unknown`.
/// @param os The stream to print to.
/// @param type The type.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, FirmwareVersion::Type type) {
	switch (type) {
	case FirmwareVersion::Type::Official:
		return os << "Official";
	case FirmwareVersion::Type::Community:
		return os << "Community";
	case FirmwareVersion::Type::Unknown:
		return os << "Unknown";
	}
	return os << "Type(" << static_cast<int>(type) << ')';
}

/// @brief Prints a firmware version as a document writes it: `c1.0.0` for a community one, `4.1.4-alpha` for an
///        official one, and `Unknown 0.0.0` for one that did not parse.
/// @param os The stream to print to.
/// @param version The version.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const FirmwareVersion& version) {
	switch (version.type()) {
	case FirmwareVersion::Type::Official:
		return os << version.version();
	case FirmwareVersion::Type::Community:
		return os << 'c' << version.version();
	case FirmwareVersion::Type::Unknown:
		break;
	}
	return os << version.type() << ' ' << version.version();
}

} // namespace deluge::serialization::version
