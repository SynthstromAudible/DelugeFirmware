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

#pragma once

#include "base/panic.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Draw a fault's call chain on the pads and flush it to the pad driver, then return.
///
/// The body of rza1_cpu_fault_report() and the contract's halt hook, which both own what
/// happens afterwards. Layout, by column pair: the faulting instruction (magenta, when it is a code address),
/// for a data abort the address it tried to access (white; read from the board, and unlit for a null pointer),
/// the interrupted code's return address less 2 (blue), up to four return addresses from the stack less 2
/// (green and cyan alternating), blank pairs, then the first four hex digits of the commit in the fault
/// type's colour on the sidebar.
/// @param fault_pc   Address of the faulting instruction; 0 for a contract halt.
/// @param fault_type Which fault it was, which picks the commit's colour.
/// @param sys_lr     The interrupted code's link register.
/// @param sys_sp     The interrupted code's stack pointer, where the call chain is walked from.
void deluge_fault_pattern_draw(uint32_t fault_pc, DelugeCpuFault fault_type, uint32_t sys_lr, uint32_t sys_sp);

/// @brief A fault's call chain for the event stream, innermost first: @p fault_pc always (the decoder reads the first
/// entry as the faulting instruction itself, so it holds that slot even when it is not code), then @p sys_lr when it
/// is code, then the return addresses the stack @p sys_sp is on holds.
/// @param out Where the chain goes: at most @p max entries.
/// @return How many it wrote.
uint32_t deluge_fault_collect_pcs(uint32_t fault_pc, uint32_t sys_lr, uint32_t sys_sp, uint32_t* out, uint32_t max);

#ifdef __cplusplus
}
#endif
