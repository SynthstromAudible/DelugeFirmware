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

/// deluge_base_contract.h — the violation path every contract check and the Rust panic handler enter: write the
/// violation's frame, mask interrupts, run the halt hook (the app's: fade the audio, draw the pad report, show the site
/// and build id), then halt. There is no resume.
#ifndef DELUGE_BASE_CONTRACT_H
#define DELUGE_BASE_CONTRACT_H

#include <stddef.h> // NOLINT(modernize-deprecated-headers): C reads this header too
#include <stdint.h> // NOLINT(modernize-deprecated-headers): C reads this header too

#ifdef __cplusplus
/// The violation entry points are `noexcept` in C++, except in host builds (DELUGE_CONTRACT_HOST), where a violation
/// inside a spec's expect_violation scope throws through them to the spec.
#if defined(DELUGE_CONTRACT_HOST) && DELUGE_CONTRACT_HOST
#define DELUGE_CONTRACT_NOEXCEPT
#else
#define DELUGE_CONTRACT_NOEXCEPT noexcept
#endif
extern "C" {
#else
#define DELUGE_CONTRACT_NOEXCEPT
#endif
/// Marks a function that never returns. The GNU spelling, in C and C++ alike: bindgen reads it from the function type
/// and binds the function as `-> !`.
#define DELUGE_CONTRACT_NORETURN __attribute__((noreturn))

/// What the halt hook is told about the violation.
typedef struct DelugeContractHalt {
	uint32_t site;   ///< The violated site's id (DELUGE_EVENTS_SITE_PANIC for a Rust panic).
	uint32_t lr;     ///< The violation function's return address: an address in the checking function.
	uint32_t sp;     ///< The stack pointer at the violation, where the pad report walks from.
	uint8_t context; ///< The DelugeTier that violated.
} DelugeContractHalt;

/// The halt hook: runs once, at the first violation, with IRQ and FIQ masked (so what it draws must work polled).
/// Never returns to the checking code: the halt follows it.
typedef void (*DelugeContractHook)(const DelugeContractHalt* halt);

/// [task] Install the hook the halt runs. One slot; a later call replaces it. Host builds keep it and never call it.
void deluge_contract_set_hook(DelugeContractHook hook) DELUGE_CONTRACT_NOEXCEPT;

/// [task] [audio] [isr] A check failed: write its frame (@p body: the site id, then the arguments), run the hook,
/// halt. @p site is the id at the front of @p body; @p lr and @p sp are the violation function's return address and
/// frame. Never returns. Host builds render the message and abort, or throw inside a spec's expect_violation scope.
DELUGE_CONTRACT_NORETURN void deluge_contract_violated(const uint8_t* body, size_t len, uint32_t site, uint32_t lr,
                                                       uint32_t sp) DELUGE_CONTRACT_NOEXCEPT;

/// [task] [audio] [isr] Run the hook and halt, writing no frame: the Rust panic handler, which wrote its own. A
/// violation raised inside the hook halts at once. Never returns.
DELUGE_CONTRACT_NORETURN void deluge_contract_halt(const DelugeContractHalt* halt) DELUGE_CONTRACT_NOEXCEPT;

/// @brief Unwind from the caller and report the call chain: on the device a backtrace frame on the event stream (at
///        most DELUGE_EVENTS_BACKTRACE_MAX PCs, innermost first); on a host build a symbolized trace on stderr. A halt
///        path's step after its own report. [task] [audio] [isr]
void deluge_contract_emit_backtrace(void) DELUGE_CONTRACT_NOEXCEPT;

/// @brief Report PCs a stack scan found (a CPU fault's, which cannot unwind from its saved registers), as a backtrace
///        marked scanned. [task] [audio] [isr]
/// @param pcs The PCs, the faulting one first.
/// @param count How many.
void deluge_contract_emit_scan(const uint32_t* pcs, size_t count) DELUGE_CONTRACT_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // DELUGE_BASE_CONTRACT_H
