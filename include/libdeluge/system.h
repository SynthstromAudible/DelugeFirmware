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

/// libdeluge/system.h — platform lifecycle and low-level services.
///
/// The platform is up before `deluge_app_init` runs.
#ifndef LIBDELUGE_SYSTEM_H
#define LIBDELUGE_SYSTEM_H

#include "abi.h"
#include "types.h" // IWYU pragma: keep — the ABI's bool and fixed-width types, under C as well as C++

#ifdef __cplusplus
extern "C" {
#endif

/// Emit debug/log text to the board's debug channel (RTT/UART), with no implicit
/// newline — the caller owns formatting. Best-effort, may be dropped. [task] [audio] [isr]
void deluge_log(const char* text) DELUGE_NOEXCEPT;

/// True if currently executing in an interrupt/ISR context (false in normal task
/// context). The scheduler uses this to refuse to yield from within an ISR.
/// Boards without preemptive interrupts (e.g. the host sim) always return false.
/// [task] [isr]
bool deluge_in_interrupt(void) DELUGE_NOEXCEPT;

/// @brief True iff the caller is executing in the audio render context.
///
/// The one context that preempts every other context touching shared audio/resource state, and
/// therefore the one context permitted to skip a mask that exists to exclude it. Distinct from
/// deluge_in_interrupt(): a lower-priority interrupt (the streaming fill executor) is not the audio
/// context, and must still mask. On the Rust BSP, deluge_in_interrupt() cannot see either handler:
/// the shared IRQ entry switches to SYS mode before dispatching.
/// [task] [audio] [isr]
/// @return true iff currently executing in the audio render context.
bool deluge_in_audio_context(void) DELUGE_NOEXCEPT;

/// Mask IRQ and FIQ, for good: a halt's first step, so that no interrupt renders audio or draws behind its report. On a
/// host build it does nothing. [task] [audio] [isr]
void deluge_mask_interrupts(void) DELUGE_NOEXCEPT;

/// Stop: mask IRQ and FIQ and wait, forever. The last thing a contract violation, a Rust panic or a CPU fault does,
/// after its report; the probe can still read memory (the event stream's ring) while the core waits. On a host build it
/// aborts the process. [task] [audio] [isr]
DELUGE_NORETURN void deluge_halt(void) DELUGE_NOEXCEPT;

/// Enter a critical section: mask interrupts so the following code runs without
/// preemption. Nestable — each ENTER must be paired with one EXIT, and only the
/// outermost pair actually toggles interrupts (a shared depth counter tracks the
/// nesting). Must be balanced. Prefer the RAII CriticalSectionGuard from C++.
///
/// This is a CPU/system primitive owned by the BSP (the RZ/A1L implementation
/// masks IRQs via CPSID/CPSIE; a host-sim would use a recursive lock or no-op;
/// Embassy would use a critical-section crate). [task] [audio] [isr]
void ENTER_CRITICAL_SECTION() DELUGE_NOEXCEPT;

/// Exit a critical section opened by ENTER_CRITICAL_SECTION(). [task] [audio] [isr]
void EXIT_CRITICAL_SECTION() DELUGE_NOEXCEPT;

#ifdef __cplusplus
}

/// RAII wrapper for ENTER/EXIT_CRITICAL_SECTION — enters on construction, exits
/// on scope end, so the pairing can't be forgotten.
struct CriticalSectionGuard {
	CriticalSectionGuard() { ENTER_CRITICAL_SECTION(); }
	~CriticalSectionGuard() { EXIT_CRITICAL_SECTION(); }
};

/// @brief Nesting depth of AudioExcludedSections that actually exclude the render (that masked, or on host took the
///        lock) in the calling context.
///
/// Sections nest; the count is per thread on host (each thread's sections are its own) and a plain global on the
/// device. The audio render's own section never counts: on the device it does not mask, so an interrupt that
/// preempts the render (the storage handler) still sees the depth of the code it interrupted.
#ifdef DELUGE_HOST
inline thread_local int32_t g_delugeAudioExcludedDepth = 0;
#else
inline int32_t g_delugeAudioExcludedDepth = 0;
#endif

/// @brief How many AudioExcludedSections the calling context is inside. [task] [isr]
/// @return The current nesting depth.
inline int32_t deluge_audio_excluded_depth() noexcept {
	return g_delugeAudioExcludedDepth;
}

/// @brief Begin excluding the audio render, unless the caller is the render itself. [task] [isr]
/// @return Whether it excluded, and so must be ended with deluge_audio_exclude_exit().
inline bool deluge_audio_exclude_enter() noexcept {
	if (deluge_in_audio_context()) {
		return false;
	}
	ENTER_CRITICAL_SECTION();
	g_delugeAudioExcludedDepth++;
	return true;
}

/// @brief End an exclusion begun by deluge_audio_exclude_enter(), if @p entered. [task] [isr]
inline void deluge_audio_exclude_exit(bool entered) noexcept {
	if (entered) {
		g_delugeAudioExcludedDepth--;
		EXIT_CRITICAL_SECTION();
	}
}

/// @brief RAII asymmetric critical section: enters iff the caller is NOT the audio render
/// (`!deluge_in_audio_context()`).
///
/// The C++ twin of the resource manager's `deluge_storage_resource::sync::Masked`. Guard every change to a structure
/// the audio render walks, and every walk. On the device the audio render skips the mask: it preempts every other
/// context, so nothing can change the structure mid-walk; every other context masks for its window. On host,
/// deluge_in_audio_context() is always false, so every thread takes the one global lock, which is what excludes the
/// audio thread's walks from another thread's changes. Its depth is deluge_audio_excluded_depth().
struct AudioExcludedSection {
	AudioExcludedSection() : entered_(deluge_audio_exclude_enter()) {}
	~AudioExcludedSection() { deluge_audio_exclude_exit(entered_); }
	AudioExcludedSection(const AudioExcludedSection&) = delete;
	AudioExcludedSection& operator=(const AudioExcludedSection&) = delete;

private:
	bool entered_;
};
#endif

#endif // LIBDELUGE_SYSTEM_H
