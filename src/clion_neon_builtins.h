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

/// @file
/// @brief GCC's NEON builtin types, for CLion's code engine only. Force-included into every C and C++ file (see
/// CMakeLists.txt); empty to the compiler.
///
/// GCC's arm_neon.h builds its vector types on builtins only GCC has (`typedef __simd128_float32_t float32x4_t`).
/// CLion's engine (which defines __RESHARPER__) can't resolve them, so every type trait on a NEON type fails to
/// substitute. Argon picks its types with such traits, so it loses e.g. `Vector::argon_type`, and with it every member
/// operator: CLion then marks each `a + b` of two Argon vectors as "No viable operator+". These stand-ins give the
/// engine real, distinct vector types. Distinct matters: Argon specialises on both uint8x8_t and poly8x8_t, say, so
/// the poly types use element types no other type does.
#ifdef __RESHARPER__

#define CLION_NEON_VECTOR(name, element, bytes) typedef element name __attribute__((vector_size(bytes)));

typedef long long __builtin_neon_di;
typedef unsigned long long __builtin_neon_udi;
typedef char __builtin_neon_poly8; // plain char: neither int8_t nor uint8_t
#ifdef __cplusplus
typedef char16_t __builtin_neon_poly16; // neither int16_t nor uint16_t
#else
typedef unsigned short __builtin_neon_poly16; // (C has no overloads or templates to tell them apart for)
#endif
typedef double __builtin_neon_poly64; // neither int64_t nor uint64_t
typedef struct {
	unsigned long long halves[2];
} __builtin_neon_poly128;

CLION_NEON_VECTOR(__simd64_int8_t, signed char, 8)
CLION_NEON_VECTOR(__simd64_int16_t, short, 8)
CLION_NEON_VECTOR(__simd64_int32_t, int, 8)
CLION_NEON_VECTOR(__simd64_uint8_t, unsigned char, 8)
CLION_NEON_VECTOR(__simd64_uint16_t, unsigned short, 8)
CLION_NEON_VECTOR(__simd64_uint32_t, unsigned int, 8)
CLION_NEON_VECTOR(__simd64_float16_t, __fp16, 8)
CLION_NEON_VECTOR(__simd64_float32_t, float, 8)
CLION_NEON_VECTOR(__simd64_bfloat16_t, __bf16, 8)
CLION_NEON_VECTOR(__simd64_poly8_t, __builtin_neon_poly8, 8)
CLION_NEON_VECTOR(__simd64_poly16_t, __builtin_neon_poly16, 8)

CLION_NEON_VECTOR(__simd128_int8_t, signed char, 16)
CLION_NEON_VECTOR(__simd128_int16_t, short, 16)
CLION_NEON_VECTOR(__simd128_int32_t, int, 16)
CLION_NEON_VECTOR(__simd128_int64_t, long long, 16)
CLION_NEON_VECTOR(__simd128_uint8_t, unsigned char, 16)
CLION_NEON_VECTOR(__simd128_uint16_t, unsigned short, 16)
CLION_NEON_VECTOR(__simd128_uint32_t, unsigned int, 16)
CLION_NEON_VECTOR(__simd128_uint64_t, unsigned long long, 16)
CLION_NEON_VECTOR(__simd128_float16_t, __fp16, 16)
CLION_NEON_VECTOR(__simd128_float32_t, float, 16)
CLION_NEON_VECTOR(__simd128_bfloat16_t, __bf16, 16)
CLION_NEON_VECTOR(__simd128_poly8_t, __builtin_neon_poly8, 16)
CLION_NEON_VECTOR(__simd128_poly16_t, __builtin_neon_poly16, 16)

#undef CLION_NEON_VECTOR

#endif // __RESHARPER__
