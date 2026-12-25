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

// libc++'s failure reporter, std::__libcpp_verbose_abort, which every libc++ abort path calls. The default writes to
// stderr through picolibc's stdio; this one formats with the printf the app already links and reports through the
// panic handler, as the device's libstdc++ shims do for that library.
#include <cstdarg>

import std.compat;

#if defined(_LIBCPP_VERSION) && !defined(DELUGE_HOST) && !IN_UNIT_TESTS
#include <__verbose_abort>
#include <printf/printf.h>

extern "C" [[noreturn]] void deluge_runtime_abort(const char* message);

namespace std::inline _LIBCPP_ABI_NAMESPACE { // where it is declared: it takes the place of the library's own
void __libcpp_verbose_abort(const char* format, ...) noexcept {
	char message[160];
	va_list args;
	va_start(args, format);
	vsnprintf_(message, sizeof message, format, args);
	va_end(args);
	deluge_runtime_abort(message);
}
} // namespace std::inline _LIBCPP_ABI_NAMESPACE
#endif
