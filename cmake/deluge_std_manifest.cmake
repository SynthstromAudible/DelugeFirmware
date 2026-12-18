# import std: included before project() in every tree. CMake builds std and std.compat from the manifest
# cmake/deluge_std_module.cmake writes to CMAKE_CXX_STDLIB_MODULES_JSON. CMake records the manifest with what it
# detected of the compiler (CMakeFiles/<version>/CMakeCXXCompiler.cmake) and reloads that record on every later
# configure, so a tree first configured with another manifest (or none: before import std) would keep it, and import
# std unavailable. Such a record is removed here, and project() detects the compiler again.
set(CMAKE_CXX_STDLIB_MODULES_JSON "${CMAKE_BINARY_DIR}/std_module/modules.json")
file(GLOB _deluge_detected "${CMAKE_BINARY_DIR}/CMakeFiles/*/CMakeCXXCompiler.cmake")
foreach(_deluge_record IN LISTS _deluge_detected)
  file(STRINGS "${_deluge_record}" _deluge_line REGEX "^set\\(CMAKE_CXX_STDLIB_MODULES_JSON ")
  if(NOT _deluge_line STREQUAL "set(CMAKE_CXX_STDLIB_MODULES_JSON \"${CMAKE_CXX_STDLIB_MODULES_JSON}\")")
    message(STATUS "import std: detecting the C++ compiler again (${_deluge_record} has another manifest)")
    file(REMOVE "${_deluge_record}")
  endif()
endforeach()
unset(_deluge_detected)
unset(_deluge_record)
unset(_deluge_line)
