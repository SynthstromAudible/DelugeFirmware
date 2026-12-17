# `import std;` and `import std.compat;` for every C++ compile: the standard library's own module sources
# (scripts/std_module_source.py copies them from its *.modules.json into the build tree), built as one module target
# per code mode, since a BMI only loads into a compile for its own target triple: deluge_std (the tree's default mode)
# and, where libraries build ARM code (deluge_library_target(... ARM)), deluge_std_arm. Every C++ compile is handed both
# modules of its mode with -fmodule-file=, so the unity-built libraries, which don't scan, import them too.
#
# Every C++ compile but a module unit's also includes the std prelude first (scripts/std_prelude.py): it imports std and
# std.compat and makes any later include of a standard header parse nothing, so no file, the third-party headers' (ETL,
# simde, the C library's <math.h> wrappers) included, parses the library a second time after the import.
#
# A target whose own compile options change the language (a probe built with the device's flags, -fsigned-char among
# them) sets DELUGE_STD_OWN: it gets std targets of its own, built with those options (deluge_std_<target>).
#
# The std targets are made at the end of the tree's top-level directory (deluge_std_module_setup, deferred), so they
# take every compile option the tree adds after including this (-m32, sanitizers, -fsigned-char, ...): a BMI loads only
# into compiles whose language options match it. The setup then orders every C++ target after them.

if(DEFINED _DELUGE_STD_MODULE_INCLUDED)
  return()
endif()
set(_DELUGE_STD_MODULE_INCLUDED TRUE)
set(_DELUGE_STD_MODULE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../scripts/std_module_source.py")
set(_DELUGE_STD_PRELUDE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../scripts/std_prelude.py")
set(_DELUGE_STD_PRELUDE "${CMAKE_BINARY_DIR}/std_module/prelude.h")

set(DELUGE_STD_MODULE_TARGETS deluge_std)
if(NOT DELUGE_HOST AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm|armv[0-9].*)$")
  list(APPEND DELUGE_STD_MODULE_TARGETS deluge_std_arm)
endif()
get_property(_std_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
# Where CMake writes a module target's BMIs (the targets are made in the top-level directory).
function(_deluge_std_bmi_dir target out)
  if(_std_multi)
    set(${out} "${CMAKE_BINARY_DIR}/CMakeFiles/${target}.dir/$<CONFIG>" PARENT_SCOPE)
  else()
    set(${out} "${CMAKE_BINARY_DIR}/CMakeFiles/${target}.dir" PARENT_SCOPE)
  endif()
endfunction()
_deluge_std_bmi_dir(deluge_std _std_bmi)
set(_std_arm_bmi "${_std_bmi}")
if(deluge_std_arm IN_LIST DELUGE_STD_MODULE_TARGETS)
  _deluge_std_bmi_dir(deluge_std_arm _std_arm_bmi)
endif()
set(_std_dir "$<IF:$<BOOL:$<TARGET_PROPERTY:DELUGE_ARM>>,${_std_arm_bmi},${_std_bmi}>")
set(_std_dir "$<IF:$<BOOL:$<TARGET_PROPERTY:DELUGE_STD_BMI_DIR>>,$<TARGET_PROPERTY:DELUGE_STD_BMI_DIR>,${_std_dir}>")
set(_std_wanted "$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<BOOL:$<TARGET_PROPERTY:DELUGE_STD_MODULE>>>>")
add_compile_options(
  "$<${_std_wanted}:-fmodule-file=std=${_std_dir}/std.pcm>"
  "$<${_std_wanted}:-fmodule-file=std.compat=${_std_dir}/std.compat.pcm>")
# Fixed copies of standard library headers (std_module_source.py --overlay), searched before the library's own: every
# C++ compile, the std targets' included, so the module and textual includes see the same declarations.
set(_DELUGE_STD_OVERLAY "${CMAKE_BINARY_DIR}/std_overlay")
file(MAKE_DIRECTORY "${_DELUGE_STD_OVERLAY}")
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-isystem${_DELUGE_STD_OVERLAY}>")
# A target with precompiled headers takes the prelude per source instead (DELUGE_STD_PRELUDE_PER_SOURCE), so its PCH,
# which compiles with the target's options but not its sources', holds none: a PCH that parsed the prelude leaves the
# C library's declarations in std (std::strcmp) unreachable from the files that use it, import or no import.
add_compile_options(
  "$<$<AND:${_std_wanted},$<NOT:$<BOOL:$<TARGET_PROPERTY:DELUGE_STD_PRELUDE_PER_SOURCE>>>>:-include${_DELUGE_STD_PRELUDE}>")

# The standard library's module sources, written to <out>/std.cppm and std.compat.cppm, and the std prelude; its include
# directory in <include_out> (for libstdc++'s backward/, which clang's bare-metal driver doesn't search).
function(_deluge_std_module_sources out include_out)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(library libstdc++)
  if(APPLE)
    set(library libc++)
  endif()
  # The flags that choose the standard library: CMAKE_CXX_FLAGS, the compiler target and sysroot, and the
  # directory's compile options that apply to C++ (the device toolchain file adds --target and --sysroot as
  # `$<$<COMPILE_LANGUAGE:C,CXX>:…>`; the host tree adds -m32).
  separate_arguments(flags NATIVE_COMMAND "${CMAKE_CXX_FLAGS}")
  if(CMAKE_CXX_COMPILER_TARGET)
    list(APPEND flags "--target=${CMAKE_CXX_COMPILER_TARGET}")
  endif()
  if(CMAKE_SYSROOT)
    list(APPEND flags "--sysroot=${CMAKE_SYSROOT}")
  endif()
  get_property(options DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY COMPILE_OPTIONS)
  foreach(option IN LISTS options)
    if(option MATCHES "^\\$<\\$<COMPILE_LANGUAGE:([A-Z,]+)>:(.*)>$")
      set(value "${CMAKE_MATCH_2}") # the next MATCHES resets CMAKE_MATCH_<n>
      if(CMAKE_MATCH_1 MATCHES "(^|,)CXX(,|$)")
        list(APPEND flags "${value}")
      endif()
    elseif(NOT option MATCHES "\\$<")
      list(APPEND flags "${option}")
    endif()
  endforeach()
  execute_process(
    COMMAND ${CMAKE_CXX_COMPILER} ${flags} -print-file-name=${library}.modules.json
    OUTPUT_VARIABLE manifest OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT IS_ABSOLUTE "${manifest}" OR NOT EXISTS "${manifest}")
    message(FATAL_ERROR "import std: ${CMAKE_CXX_COMPILER} finds no ${library}.modules.json")
  endif()
  execute_process(COMMAND ${Python3_EXECUTABLE} ${_DELUGE_STD_MODULE_SCRIPT} "${manifest}" "${out}"
    --overlay "${_DELUGE_STD_OVERLAY}"
    RESULT_VARIABLE result)
  if(result)
    message(FATAL_ERROR "import std: scripts/std_module_source.py failed for ${manifest}")
  endif()
  set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
  file(READ "${manifest}" json)
  string(JSON path GET "${json}" modules 0 source-path)
  cmake_path(GET manifest PARENT_PATH manifest_dir)
  cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${manifest_dir}" NORMALIZE)
  cmake_path(GET path PARENT_PATH bits)
  cmake_path(GET bits PARENT_PATH include)
  set(${include_out} "${include}" PARENT_SCOPE)

  # The prelude guards the headers a compile of std.cppm parses, so it takes that compile's flags.
  if(library STREQUAL "libc++")
    file(CONFIGURE OUTPUT "${_DELUGE_STD_PRELUDE}" CONTENT
      "#ifndef DELUGE_MODULE_UNIT\nimport std;\n#endif\n")
    return()
  endif()
  set(deps "${out}/std.d")
  execute_process(
    COMMAND ${CMAKE_CXX_COMPILER} ${flags} -std=gnu++${DELUGE_CXX_STANDARD} -w
      -Wno-reserved-module-identifier "-isystem${_DELUGE_STD_OVERLAY}" "-isystem${include}/backward"
      -M -MF "${deps}" -x c++ "${out}/std.cppm"
    RESULT_VARIABLE result ERROR_VARIABLE error)
  if(result)
    message(FATAL_ERROR "import std: listing the headers of ${out}/std.cppm failed:\n${error}")
  endif()
  execute_process(COMMAND ${Python3_EXECUTABLE} ${_DELUGE_STD_PRELUDE_SCRIPT} "${deps}" "${include}" "${_DELUGE_STD_PRELUDE}" RESULT_VARIABLE result)
  if(result)
    message(FATAL_ERROR "import std: scripts/std_prelude.py failed")
  endif()
endfunction()

# Hands the prelude to each of <target>'s C++ sources rather than the whole target (DELUGE_STD_PRELUDE_PER_SOURCE).
function(_deluge_prelude_per_source target)
  set_target_properties(${target} PROPERTIES DELUGE_STD_PRELUDE_PER_SOURCE TRUE)
  get_target_property(sources ${target} SOURCES)
  get_target_property(source_dir ${target} SOURCE_DIR)
  foreach(source IN LISTS sources)
    if(source MATCHES "\\$<" OR NOT source MATCHES "\\.(cpp|cc|cxx)$")
      continue()
    endif()
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${source_dir}" NORMALIZE)
    set_property(SOURCE "${source}" TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_OPTIONS
      "-include${_DELUGE_STD_PRELUDE}")
  endforeach()
endfunction()

# Marks <target>'s module units (interfaces and implementation units alike: a file that opens with a module
# declaration or `module;`) DELUGE_MODULE_UNIT, which empties the std prelude for them: nothing may precede their
# module declaration.
function(_deluge_mark_module_units target)
  get_target_property(sets ${target} CXX_MODULE_SETS)
  if(NOT sets)
    return()
  endif()
  get_target_property(sources ${target} SOURCES)
  foreach(set IN LISTS sets)
    if(set STREQUAL "CXX_MODULES")
      get_target_property(files ${target} CXX_MODULE_SET)
    else()
      get_target_property(files ${target} CXX_MODULE_SET_${set})
    endif()
    list(APPEND sources ${files})
  endforeach()
  get_target_property(source_dir ${target} SOURCE_DIR)
  foreach(source IN LISTS sources)
    if(source MATCHES "\\$<" OR NOT source MATCHES "\\.(cppm|cpp|cc|cxx)$")
      continue()
    endif()
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${source_dir}" NORMALIZE)
    file(STRINGS "${source}" declaration REGEX "^(export )?module( [A-Za-z_][A-Za-z0-9_.:]*)?;" LIMIT_COUNT 1)
    if(declaration)
      set_property(SOURCE "${source}" TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS
        DELUGE_MODULE_UNIT)
    endif()
  endforeach()
endfunction()

# One std module target, in the given code mode, with any further compile options.
function(_deluge_std_module_target target sources include arm)
  add_library(${target} OBJECT)
  target_sources(${target} PUBLIC FILE_SET CXX_MODULES BASE_DIRS "${sources}"
    FILES "${sources}/std.cppm" "${sources}/std.compat.cppm")
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON
    CXX_SCAN_FOR_MODULES ON DELUGE_STD_MODULE TRUE)
  target_compile_options(${target} PRIVATE
    ${DELUGE_COMMON_COMPILE_OPTIONS} -w -Wno-reserved-module-identifier "-isystem${include}/backward"
    $<$<BOOL:${arm}>:-marm> ${ARGN})
endfunction()

# Makes the std targets, then orders every other C++ target of the tree after them (their BMIs are inputs no scan
# reports for the unity libraries). Deferred to the end of the tree's top-level directory.
function(deluge_std_module_setup)
  set(sources "${CMAKE_BINARY_DIR}/std_module")
  _deluge_std_module_sources("${sources}" include)
  _deluge_std_module_target(deluge_std "${sources}" "${include}" FALSE)
  if(deluge_std_arm IN_LIST DELUGE_STD_MODULE_TARGETS)
    _deluge_std_module_target(deluge_std_arm "${sources}" "${include}" TRUE)
  endif()
  # A target's compiles wait for a library it depends on only up to that library's own prerequisites (Ninja), but for
  # a custom target in full: every C++ target depends on this one, which depends on the std targets, so the BMIs exist
  # before anything that imports them compiles.
  add_custom_target(deluge_std_modules)
  add_dependencies(deluge_std_modules ${DELUGE_STD_MODULE_TARGETS})
  set_target_properties(deluge_std_modules PROPERTIES DELUGE_STD_MODULE TRUE)
  set(pending "${CMAKE_SOURCE_DIR}")
  while(pending)
    list(POP_FRONT pending dir)
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    list(APPEND pending ${subdirs})
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
      get_target_property(type ${target} TYPE)
      get_target_property(is_std ${target} DELUGE_STD_MODULE)
      if(is_std OR type STREQUAL "INTERFACE_LIBRARY" OR type STREQUAL "UTILITY")
        continue()
      endif()
      add_dependencies(${target} deluge_std_modules)
      _deluge_mark_module_units(${target})
      get_target_property(pch ${target} PRECOMPILE_HEADERS)
      get_target_property(pch_from ${target} PRECOMPILE_HEADERS_REUSE_FROM)
      if(pch OR pch_from)
        _deluge_prelude_per_source(${target})
      endif()
      get_target_property(own ${target} DELUGE_STD_OWN)
      if(own)
        get_target_property(options ${target} COMPILE_OPTIONS)
        _deluge_std_module_target(deluge_std_${target} "${sources}" "${include}" FALSE ${options})
        _deluge_std_bmi_dir(deluge_std_${target} bmi)
        set_target_properties(${target} PROPERTIES DELUGE_STD_BMI_DIR "${bmi}")
        add_dependencies(${target} deluge_std_${target})
      endif()
    endforeach()
  endwhile()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL deluge_std_module_setup)
