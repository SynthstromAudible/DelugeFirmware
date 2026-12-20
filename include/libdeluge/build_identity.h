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

#ifndef LIBDELUGE_BUILD_IDENTITY_H
#define LIBDELUGE_BUILD_IDENTITY_H

#include "abi.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// The commit and work-tree state an image was built from.
typedef struct DelugeBuildIdentity {
	const char* commit; ///< git's short commit hash, NUL-terminated; "unknown" outside a git work tree
	bool dirty;         ///< the work tree had uncommitted changes when the image was built
} DelugeBuildIdentity;

/// @brief The commit and work-tree state this image was built from. [audio] [task] [isr]
///
/// The device image and the emulator report the git state they were built at; every other host build reports the
/// fixed commit "test", clean. Only returns a pointer to static data, so a fault path may call it.
/// @return a static description; never null, never changes.
const DelugeBuildIdentity* deluge_build_identity(void) DELUGE_NOEXCEPT;

/// @brief The image's linker build id, the one its event stream's heartbeats carry and an ELF archive files it by: its
/// bytes at `*bytes`, and how many. A host build has none: zero, and `*bytes` null. Static data, so a fault path may
/// call it. [audio] [task] [isr]
/// @param bytes Set to the id's first byte.
/// @return The id's length in bytes.
size_t deluge_build_id(const uint8_t** bytes) DELUGE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_BUILD_IDENTITY_H
