# Which LLVM tools the device build runs: the dbt toolchain's (Arm Toolchain for Embedded, `atfe/bin`), or, when
# DELUGE_LLVM_ROOT names an LLVM install (e.g. tools/llvm_dev.py's), that install's. With DELUGE_LLVM_ROOT set, every
# tool comes from its bin/ and from nowhere else, so a build never mixes two compilers.

# deluge_find_llvm_tool(<var> <name> <toolchain bin>): sets <var> to the tool's path, or stops configure naming where it
# looked.
function(deluge_find_llvm_tool var name toolchain_bin)
  if(NOT "$ENV{DELUGE_LLVM_ROOT}" STREQUAL "")
    set(bin "$ENV{DELUGE_LLVM_ROOT}/bin")
    set(why "DELUGE_LLVM_ROOT is set, but ")
  else()
    set(bin "${toolchain_bin}")
    set(why "")
  endif()
  find_program(found NAMES ${name} PATHS "${bin}" NO_DEFAULT_PATH NO_CACHE)
  if(NOT found)
    message(FATAL_ERROR "${why}${bin} has no ${name}")
  endif()
  set(${var} "${found}" PARENT_SCOPE)
endfunction()

# deluge_report_llvm_root(<toolchain bin>): says at configure time where the LLVM tools come from and, for a deluge-dev
# install, which upstream base and how many fix branches it carries.
function(deluge_report_llvm_root toolchain_bin)
  if("$ENV{DELUGE_LLVM_ROOT}" STREQUAL "")
    message(STATUS "LLVM tools: ${toolchain_bin} (dbt toolchain)")
    return()
  endif()
  message(STATUS "LLVM tools: $ENV{DELUGE_LLVM_ROOT}/bin")
  set(record "$ENV{DELUGE_LLVM_ROOT}/deluge-dev.txt")
  if(EXISTS "${record}")
    file(STRINGS "${record}" lines)
    list(GET lines 0 base_line)
    string(REGEX MATCH "^base ([0-9a-f]+)" _ "${base_line}")
    string(SUBSTRING "${CMAKE_MATCH_1}" 0 12 base)
    list(LENGTH lines count)
    math(EXPR branches "${count} - 1")
    message(STATUS "deluge-dev: base ${base}, ${branches} branches")
  endif()
endfunction()
