# Which LLVM tools the device build runs. DELUGE_LLVM_ROOT (an LLVM install, e.g. tools/llvm_dev.py's) replaces
# them wholesale: with it set, every tool comes from its bin/ and from nowhere else, so a build never mixes two
# compilers. Unset, they come from PATH.

# deluge_find_llvm_tool(<var> <name>): sets <var> to the tool's path, or stops configure naming where it looked.
function(deluge_find_llvm_tool var name)
  if(NOT "$ENV{DELUGE_LLVM_ROOT}" STREQUAL "")
    set(bin "$ENV{DELUGE_LLVM_ROOT}/bin")
    find_program(found NAMES ${name} PATHS "${bin}" NO_DEFAULT_PATH NO_CACHE)
    if(NOT found)
      message(FATAL_ERROR "DELUGE_LLVM_ROOT is set, but ${bin} has no ${name}")
    endif()
  else()
    find_program(found NAMES ${name} NO_CACHE REQUIRED)
  endif()
  set(${var} "${found}" PARENT_SCOPE)
endfunction()

# deluge_report_llvm_root(): says at configure time where the LLVM tools come from and, for a deluge-dev install,
# which upstream base and how many fix branches it carries.
function(deluge_report_llvm_root)
  if("$ENV{DELUGE_LLVM_ROOT}" STREQUAL "")
    message(STATUS "LLVM tools: PATH")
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
