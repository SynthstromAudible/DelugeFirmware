include_guard(GLOBAL)

include(${CMAKE_CURRENT_LIST_DIR}/library_warnings.cmake)

# Off in the coverage tree (scripts/tasks/test_builds.py, HostAppCov): tests/reach.toml needs each object built from one
# source, so a covered line names the one unit whose headers and imports a gate reaches.
option(DELUGE_UNITY_BUILD "Compile each library's C++ sources in unity batches" ON)

# deluge_library_target(<target> [ARM])
#
# The flags every library below the app builds with: a unity build (unless DELUGE_UNITY_BUILD is off) and no LTO (so
# -finline-functions does the inlining, at the default threshold; the C++ batches are cmake/deluge_std_module.cmake's,
# since CMake leaves scanned sources out of its own). The app keeps an inline threshold of 5, which keeps its image
# small; library code inlines more, since DSP code needs it (the mod-matrix spike measured its evaluator 15 % slower
# with only always_inline functions inlined). DELUGE_LIBRARY marks the target so that the app's threshold leaves it
# alone.
#
# A library builds in the app's Thumb mode; ARM marks DSP code, which builds in ARM mode when compiling for an ARM
# target (the device and the ARM unit tree), not the host simulator. A library of either mode imports any module: clang
# loads a module only into a compile for the module's own target, so CMake compiles a module library's interfaces again
# for each importer whose compile options differ (a synthesized target, BMIs only), and the module's objects, built once
# in its own library's mode, are linked once. The importer links the module library directly for CMake to synthesize
# it (cmake/deluge_std_module.cmake, _deluge_link_reached_modules).
function(deluge_library_target target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "ARM" "" "")
  # 32-bit ARM only: "arm" (the device and unit-arm toolchains) or "armv7l" and the like; arm64 hosts have no -marm.
  if(arg_ARM AND NOT DELUGE_HOST AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm|armv[0-9].*)$")
    set(arm_mode "-marm")
    set_target_properties(${target} PROPERTIES DELUGE_ARM TRUE)
  else()
    set(arm_mode "")
  endif()
  set_target_properties(${target} PROPERTIES
    C_STANDARD ${DELUGE_C_STANDARD}
    C_STANDARD_REQUIRED ON
    CXX_STANDARD ${DELUGE_CXX_STANDARD}
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS ON
    UNITY_BUILD ${DELUGE_UNITY_BUILD}
    DELUGE_LIBRARY TRUE
  )
  target_compile_definitions(${target} PUBLIC
    $<$<CONFIG:DEBUG,RELWITHDEBINFO>:IN_HARDWARE_DEBUG=1>
  )
  deluge_library_warnings(${target})
  target_compile_options(${target} PRIVATE
    ${DELUGE_COMMON_COMPILE_OPTIONS}
    "-fno-lto"
    "-finline-functions"
    ${arm_mode}
  )
endfunction()
