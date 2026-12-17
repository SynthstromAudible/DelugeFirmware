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

// The run-time ABI's copy, move and fill entries the self-check calls (bench/memory_check.cpp), for a host that does
// not have them: an Arm EABI C library defines them itself.
#if !defined(__ARM_EABI__)
#include <cstddef>
#include <cstring>

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {
void __aeabi_memcpy(void* dst, const void* src, std::size_t bytes) {
	std::memcpy(dst, src, bytes);
}
void __aeabi_memmove(void* dst, const void* src, std::size_t bytes) {
	std::memmove(dst, src, bytes);
}
void __aeabi_memset(void* dst, std::size_t bytes, int value) {
	std::memset(dst, value, bytes);
}
void __aeabi_memclr(void* dst, std::size_t bytes) {
	std::memset(dst, 0, bytes);
}
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#endif
