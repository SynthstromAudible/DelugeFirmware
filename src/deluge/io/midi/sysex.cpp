/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute
 * it and/or modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation, either version 3 of the License,
 * or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "io/midi/sysex.h"
#include "definitions.h"
#include "io/debug/debug_log.h"
#include "io/debug/event_drain.h"
#include "io/debug/print.h"
#include "libdeluge/trace.h"
#include "memory/alloc_metadata.h"
#include "memory/memory_log.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::log::literals;

#if MEM_GUARD
// Baseline for the leak snapshot/diff workflow (Debug sysex subcommand 3). Persists between sysex calls so a developer
// can snapshot, drive the suspect operation, then ask for everything that leaked since.
namespace {
mem_guard::Snapshot g_leakSnapshot = 0;
}
#endif

void Debug::sysexReceived(deluge::midi::GroupRef from, uint8_t* data, int32_t len) {
	if (len < 3) {
		return;
	}

	// Subcommand is second byte of payload
	switch (data[1]) {
	case 0:
		// The cable drains the event ring from here on. The announcement goes first, so a probe still reading the ring
		// sees it before the drain takes the frames.
		if (data[2] == 1) {
			deluge::debug::debug_log::info("EVENTS-DRAIN on={on}"_f, true);
			midiDebugCable = &from.device();
		}
		else if (data[2] == 0) {
			deluge::debug::debug_log::info("EVENTS-DRAIN on={on}"_f, false);
			midiDebugCable = nullptr;
		}
		break;

	case 3:
		// Leak hunting (MEM_GUARD builds only). data[2]: 0 = take snapshot baseline, 1 = report what leaked since the
		// last snapshot, 2 = report ALL live allocations. Output goes to the memory channel, with the
		// rest of MEM_GUARD's reporting.
#if MEM_GUARD
		switch (data[2]) {
		case 0:
			g_leakSnapshot = mem_guard::snapshot();
			deluge::memory::memory_log::info("mem guard leak snapshot taken at epoch {} ({} live)"_f, g_leakSnapshot,
			                                 mem_guard::liveAllocations());
			break;
		case 1:
			mem_guard::reportOutstanding(g_leakSnapshot);
			break;
		case 2:
			mem_guard::reportOutstanding(0);
			break;
		default:
			break;
		}
#endif
		break;

	case 4:
		// A channel's runtime level: [04][the name's hash, five 7-bit bytes, low first][level].
		if (const auto command =
		        deluge::debug::levelCommand(std::span<const uint8_t>{data, static_cast<size_t>(len)})) {
			deluge_trace_set_level(command->first, command->second);
		}
		break;

	case 5:
		// A contract violation on request, so a rig can see the halt end to end: the violation's event, its
		// backtrace, the halt screen and the pad report.
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::fail("SYSEX-HALT requested"_f);
		}
		break;

	default:
		break;
	}
}
