// libc++'s failure reporter, std::__libcpp_verbose_abort, which every libc++ abort path calls. The default writes to
// stderr through picolibc's stdio; this one formats with the printf the app already links and reports through the
// panic handler, as the device's libstdc++ shims do for that library.
#include <cstdarg>
#include <cstddef>

#if defined(_LIBCPP_VERSION) && !defined(DELUGE_HOST) && !IN_UNIT_TESTS
#include <__verbose_abort>
#include <printf/printf.h>

extern "C" [[noreturn]] void deluge_runtime_abort(const char* message);

void std::__libcpp_verbose_abort(const char* format, ...) noexcept {
	char message[160];
	va_list args;
	va_start(args, format);
	vsnprintf_(message, sizeof message, format, args);
	va_end(args);
	deluge_runtime_abort(message);
}
#endif
