// The firmware's arm_neon_shim.h gives clang (and clangd) NEON's types on ARM; the tests run on a host, whose NEON is
// SIMDe's, as arm_neon.h gives it here, whichever compiler builds them.
#pragma once
#include "arm_neon.h" // IWYU pragma: export
