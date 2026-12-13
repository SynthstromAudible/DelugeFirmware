// libFuzzer prints which of the firmware's functions and edges a corpus reaches (-print_coverage=1) only if it can
// describe an address, which a sanitizer's runtime does. The fuzzers have none, so these describe each address as
// itself, and fuzz_coverage.py looks the addresses up in the fuzzer's own debug information (FUZZING.md, "Coverage").
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <link.h>

namespace {
// Where the fuzzer is loaded: its addresses in its debug information are this much lower, as it's position independent.
uintptr_t loadedAt() {
	static const uintptr_t at = [] {
		uintptr_t first = 0;
		dl_iterate_phdr(
		    [](dl_phdr_info* info, size_t /*size*/, void* data) {
			    *static_cast<uintptr_t*>(data) = info->dlpi_addr;
			    return 1; // The first is the fuzzer itself.
		    },
		    &first);
		return first;
	}();
	return at;
}
} // namespace

extern "C" {

// fmt asks for a function (%F), a file (%s) or a line (%l): each is given as the address in the fuzzer's file, the
// line as 0.
void __sanitizer_symbolize_pc(void* pc, const char* fmt, char* out_buf, size_t out_buf_size) {
	if (std::strcmp(fmt, "%l") == 0) {
		std::snprintf(out_buf, out_buf_size, "0");
		return;
	}
	std::snprintf(out_buf, out_buf_size, "0x%lx",
	              static_cast<unsigned long>(reinterpret_cast<uintptr_t>(pc) - loadedAt()));
}

// Every instrumented address is the fuzzer's own: the firmware is linked into it.
int __sanitizer_get_module_and_offset_for_pc(void* pc, char* module_path, size_t module_path_len, void** pc_offset) {
	std::snprintf(module_path, module_path_len, "fuzzer");
	*pc_offset = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(pc) - loadedAt());
	return 1;
}
}
