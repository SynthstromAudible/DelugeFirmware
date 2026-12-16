# `import std;` and `import std.compat;` for every C++ compile: the standard library's own module sources
# (scripts/std_module_source.py copies them from its *.modules.json into the build tree), built as one module target
# per code mode, since a BMI only loads into a compile for its own target triple: deluge_std (the tree's default mode)
# and, where libraries build ARM code (deluge_library_target(... ARM)), deluge_std_arm. Every C++ compile is handed both
# modules of its mode with -fmodule-file=, so the unity-built libraries, which don't scan, import them too;
# deluge_std_module_dependencies(), called at the end of each tree, orders every C++ target after them.

if(DEFINED _DELUGE_STD_MODULE_INCLUDED)
  return()
endif()
set(_DELUGE_STD_MODULE_INCLUDED TRUE)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(_std_library libstdc++)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU" AND APPLE)
  set(_std_library libc++)
endif()
# The flags that choose the standard library: CMAKE_CXX_FLAGS, the compiler target, and the directory's compile
# options that apply to C++ (the device toolchain file adds --target and --sysroot as `$<$<COMPILE_LANGUAGE:C,CXX>:…>`).
separate_arguments(_std_flags NATIVE_COMMAND "${CMAKE_CXX_FLAGS}")
if(CMAKE_CXX_COMPILER_TARGET)
  list(APPEND _std_flags "--target=${CMAKE_CXX_COMPILER_TARGET}")
endif()
if(CMAKE_SYSROOT)
  list(APPEND _std_flags "--sysroot=${CMAKE_SYSROOT}")
endif()
get_property(_std_options DIRECTORY PROPERTY COMPILE_OPTIONS)
foreach(_std_option IN LISTS _std_options)
  if(_std_option MATCHES "^\\$<\\$<COMPILE_LANGUAGE:([A-Z,]+)>:(.*)>$")
    if(CMAKE_MATCH_1 MATCHES "(^|,)CXX(,|$)")
      list(APPEND _std_flags "${CMAKE_MATCH_2}")
    endif()
  elseif(NOT _std_option MATCHES "\\$<")
    list(APPEND _std_flags "${_std_option}")
  endif()
endforeach()
execute_process(
  COMMAND ${CMAKE_CXX_COMPILER} ${_std_flags} -print-file-name=${_std_library}.modules.json
  OUTPUT_VARIABLE _std_manifest OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT IS_ABSOLUTE "${_std_manifest}" OR NOT EXISTS "${_std_manifest}")
  message(FATAL_ERROR "import std: ${CMAKE_CXX_COMPILER} finds no ${_std_library}.modules.json")
endif()
set(_std_sources "${CMAKE_BINARY_DIR}/std_module")
execute_process(
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../scripts/std_module_source.py "${_std_manifest}" "${_std_sources}"
  RESULT_VARIABLE _std_result)
if(_std_result)
  message(FATAL_ERROR "import std: scripts/std_module_source.py failed for ${_std_manifest}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_std_manifest}")
file(STRINGS "${_std_manifest}" _std_json NEWLINE_CONSUME)
string(JSON _std_path GET "${_std_json}" modules 0 source-path)
cmake_path(GET _std_manifest PARENT_PATH _std_manifest_dir)
cmake_path(ABSOLUTE_PATH _std_path BASE_DIRECTORY "${_std_manifest_dir}" NORMALIZE)
cmake_path(GET _std_path PARENT_PATH _std_bits)
cmake_path(GET _std_bits PARENT_PATH _std_include)

# deluge_std_module_target(<target> [ARM]): one std module target; its BMIs' paths in <target>_BMI_DIR.
function(deluge_std_module_target target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "ARM" "" "")
  add_library(${target} OBJECT)
  target_sources(${target} PUBLIC FILE_SET CXX_MODULES BASE_DIRS "${_std_sources}"
    FILES "${_std_sources}/std.cppm" "${_std_sources}/std.compat.cppm")
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON
    CXX_SCAN_FOR_MODULES ON DELUGE_STD_MODULE TRUE)
  target_compile_options(${target} PRIVATE
    ${DELUGE_COMMON_COMPILE_OPTIONS} -w -Wno-reserved-module-identifier "-isystem${_std_include}/backward"
    $<$<BOOL:${arg_ARM}>:-marm>)
  get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(multi)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.dir/$<CONFIG>")
  else()
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.dir")
  endif()
  set(${target}_BMI_DIR "${dir}" PARENT_SCOPE)
endfunction()

deluge_std_module_target(deluge_std)
set(_std_bmi "${deluge_std_BMI_DIR}")
set(_std_arm_bmi "${deluge_std_BMI_DIR}")
set(DELUGE_STD_MODULE_TARGETS deluge_std)
if(NOT DELUGE_HOST AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm|armv[0-9].*)$")
  deluge_std_module_target(deluge_std_arm ARM)
  set(_std_arm_bmi "${deluge_std_arm_BMI_DIR}")
  list(APPEND DELUGE_STD_MODULE_TARGETS deluge_std_arm)
endif()

set(_std_dir "$<IF:$<BOOL:$<TARGET_PROPERTY:DELUGE_ARM>>,${_std_arm_bmi},${_std_bmi}>")
set(_std_wanted "$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<BOOL:$<TARGET_PROPERTY:DELUGE_STD_MODULE>>>>")
add_compile_options(
  "$<${_std_wanted}:-fmodule-file=std=${_std_dir}/std.pcm>"
  "$<${_std_wanted}:-fmodule-file=std.compat=${_std_dir}/std.compat.pcm>")

# Every C++ target of this tree builds after the std modules (their BMIs are inputs no scan reports for the unity
# libraries). Call once, at the end of the tree's top-level CMakeLists.txt.
function(deluge_std_module_dependencies)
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
      add_dependencies(${target} ${DELUGE_STD_MODULE_TARGETS})
    endforeach()
  endwhile()
endfunction()
