// The panic contract (base/panic.h) for spec binaries linking a standalone library. Nothing freezes any more (every
// impossible state is a contract violation); a freeze that still arrives ends the run.
#include "base/panic.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" void freezeWithError(char const* errmsg) {
	std::fprintf(stderr, "freeze: %s\n", errmsg != nullptr ? errmsg : "(null)");
	std::abort();
}

extern "C" void fault_handler_print_freeze_pointers(uint32_t, uint32_t) {
}
