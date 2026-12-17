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

// The firmware's memmove: copies in the widest NEON blocks the two pointers' common alignment allows, forwards when the
// destination is below the source and backwards when it is above, and calls memcpy when the ranges do not overlap.
//
// Each block is loaded whole before it is stored, and the copy runs away from the bytes it has not read yet, so a
// store never lands on source bytes still to be loaded. Built with -fno-builtin: the byte loops must stay loops, not
// become calls to memcpy or memmove, which would be this function or recurse into it.
#include <arm_neon.h>
#include <stddef.h>
#include <stdint.h>

void* memcpy(void* dst, const void* src, size_t len);

/// The widest block both pointers can be aligned to at once: 16 or 8 bytes, or 1 when they disagree in their low
/// three bits.
static size_t common_block(const uint8_t* dst, const uint8_t* src) {
	const uintptr_t differ = (uintptr_t)dst ^ (uintptr_t)src;
	if ((differ & 15U) == 0) {
		return 16;
	}
	if ((differ & 7U) == 0) {
		return 8;
	}
	return 1;
}

/// Copies @p len bytes from @p src up to @p dst, lowest first: right when @p dst is below an overlapping @p src.
static void copy_forwards(uint8_t* dst, const uint8_t* src, size_t len) {
	const size_t block = common_block(dst, src);
	if (block > 1) {
		while (len > 0 && ((uintptr_t)dst & (block - 1)) != 0) {
			*dst++ = *src++;
			--len;
		}
	}
	if (block == 16) {
		while (len >= 128) {
			const uint8x16x4_t low = vld1q_u8_x4(src);
			const uint8x16x4_t high = vld1q_u8_x4(src + 64);
			vst1q_u8_x4(dst, low);
			vst1q_u8_x4(dst + 64, high);
			src += 128;
			dst += 128;
			len -= 128;
		}
		while (len >= 16) {
			vst1q_u8(dst, vld1q_u8(src));
			src += 16;
			dst += 16;
			len -= 16;
		}
	}
	else if (block == 8) {
		while (len >= 8) {
			vst1_u8(dst, vld1_u8(src));
			src += 8;
			dst += 8;
			len -= 8;
		}
	}
	while (len > 0) {
		*dst++ = *src++;
		--len;
	}
}

/// Copies @p len bytes from @p src up to @p dst, highest first: right when @p dst is above an overlapping @p src.
static void copy_backwards(uint8_t* dst, const uint8_t* src, size_t len) {
	const size_t block = common_block(dst, src);
	dst += len;
	src += len;
	if (block > 1) {
		while (len > 0 && ((uintptr_t)dst & (block - 1)) != 0) {
			*--dst = *--src;
			--len;
		}
	}
	if (block == 16) {
		while (len >= 128) {
			const uint8x16x4_t high = vld1q_u8_x4(src - 64);
			const uint8x16x4_t low = vld1q_u8_x4(src - 128);
			vst1q_u8_x4(dst - 64, high);
			vst1q_u8_x4(dst - 128, low);
			src -= 128;
			dst -= 128;
			len -= 128;
		}
		while (len >= 16) {
			src -= 16;
			dst -= 16;
			vst1q_u8(dst, vld1q_u8(src));
			len -= 16;
		}
	}
	else if (block == 8) {
		while (len >= 8) {
			src -= 8;
			dst -= 8;
			vst1_u8(dst, vld1_u8(src));
			len -= 8;
		}
	}
	while (len > 0) {
		*--dst = *--src;
		--len;
	}
}

void* memmove(void* dst, const void* src, size_t len) {
	uint8_t* const to = dst;
	const uint8_t* const from = src;
	// Unsigned differences: each is at least len when the ranges are disjoint, whichever lies lower.
	if ((uintptr_t)to - (uintptr_t)from >= len && (uintptr_t)from - (uintptr_t)to >= len) {
		return memcpy(dst, src, len);
	}
	if (to < from) {
		copy_forwards(to, from, len);
	}
	else if (to > from) {
		copy_backwards(to, from, len);
	}
	return dst;
}

// The run-time ABI's moves, which clang and rustc call: memmove's arguments, a void result.
void __aeabi_memmove(void* dst, const void* src, size_t len) __attribute__((alias("memmove")));
void __aeabi_memmove4(void* dst, const void* src, size_t len) __attribute__((alias("memmove")));
void __aeabi_memmove8(void* dst, const void* src, size_t len) __attribute__((alias("memmove")));
