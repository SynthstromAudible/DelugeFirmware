/*
 * Copyright © 2014-2025 Synthstrom Audible Limited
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

/// libdeluge.h — umbrella include for the hardware boundary.
///
/// The portable Deluge application includes these headers and nothing from a HAL
/// or a BSP implementation. See include/libdeluge/README.md for the rules and
/// docs/dev/libdeluge_bsp_design.md for the design.
#ifndef LIBDELUGE_H
#define LIBDELUGE_H

#include "abi.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "app.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "audio_format.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "audio_io.h"    // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "audio_load.h"  // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "audio_ports.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "block_device.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "board.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "boot.h"  // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "build_identity.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "card.h"    // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "channel.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "clock.h"   // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "control_surface.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "cv_gate.h"    // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "display.h"    // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "encoder_io.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "fault.h"      // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "file_bytes.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "file_directory.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "file_io.h"     // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "file_prefix.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "file_stream.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "flash.h"       // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "memory.h"      // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "midi_io.h"     // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "scheduler.h"   // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "signals.h"     // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "storage_busy.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "stream_io.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "streaming_loader.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "system.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "tier.h"   // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "timed_output.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "trace.h"     // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "types.h"     // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "usb.h"       // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it
#include "usb_audio.h" // IWYU pragma: export — the libdeluge umbrella: bindgen and C users take the whole ABI from it

/* Including the umbrella is always correct. Including one header is a
 * build-time economy, not a boundary. */

#endif // LIBDELUGE_H
