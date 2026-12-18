# deluge_platform_mem: the device's memcpy, memset and memmove, under every name the compilers call (routines.S,
# memmove.c). The device link names the archive and forces its symbols in (src/platform/device/build/device.rs), so
# these replace the C library's and Rust's compiler_builtins' (weak) definitions.
add_library(deluge_platform_mem STATIC routines.S memmove.c)
target_include_directories(deluge_platform_mem PUBLIC ${CMAKE_CURRENT_LIST_DIR})
# Out of LTO: the code generator emits calls to these names after LTO has run, so their definitions must be ordinary
# objects; and -fno-builtin keeps memmove's byte loops from becoming calls to memcpy or memmove.
set_source_files_properties(memmove.c PROPERTIES COMPILE_OPTIONS "-fno-lto;-fno-builtin")
