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

/// base/panic.h — the panic / fatal-error primitive.
///
/// Part of base, which sits *below* the application, the BSP and
/// the HAL: every layer may panic. Its headers live under src/ so they
/// resolve through the universal `-I src` include path every target already has
/// (this is also why definitions.h — included by vendored libs that lack the
/// libdeluge boundary path — can pull it in).
///
/// The fault entry points, and the fault kinds they draw: the board's fault vectors call rza1_cpu_fault_report(), which
/// draws the fault's call chain on the pads (io/debug/fault_pattern.cpp) through the board's libdeluge/fault.h hooks
/// and halts. An impossible state in the app is a contract violation (deluge.base.contract), whose halt hook draws the
/// same report.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief What stopped the CPU, as the fault vectors and the contract's halt hook report it.
///
/// The values are the HAL's: its fault vectors pass them in a register, so they must not change.
typedef enum DelugeCpuFault : uint32_t {
	DELUGE_CPU_FAULT_UNDEFINED = 0,      ///< Undefined instruction.
	DELUGE_CPU_FAULT_PREFETCH_ABORT = 1, ///< Instruction fetch from an address that can't be executed.
	DELUGE_CPU_FAULT_DATA_ABORT = 2,     ///< Load or store to an address that can't be accessed.
	DELUGE_CPU_FAULT_RESERVED = 3,       ///< The reserved vector (unreachable on the Cortex-A9).
	DELUGE_CPU_FAULT_RUST_PANIC = 0xD,   ///< A Rust panic in the board support, not a CPU exception.
	DELUGE_CPU_FAULT_CONTRACT = 0xE,     ///< A contract violation, not a CPU exception.
	DELUGE_CPU_FAULT_SVC = 0xF,          ///< Supervisor call; nothing makes them, so it is a fault.
} DelugeCpuFault;

/// @brief The board's CPU fault vectors hand over here: draw the fault on the pads and halt.
/// @param fault_pc   Address of the faulting instruction.
/// @param fault_type Which exception it was.
/// @param sys_lr     The interrupted code's link register: the return address of the call that went wrong.
/// @param sys_sp     The interrupted code's stack pointer, where the call chain is walked from.
[[noreturn]] void rza1_cpu_fault_report(uint32_t fault_pc, DelugeCpuFault fault_type, uint32_t sys_lr, uint32_t sys_sp);

#ifdef __cplusplus
}
#endif
