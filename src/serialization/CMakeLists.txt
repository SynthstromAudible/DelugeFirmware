# deluge_serialization: the format-agnostic document tree (Value), the XML and JSON parsers that build it, and the
# firmware version a document records.
# Standard library only (plus base/panic.h); scripts/check_layers.py (its library in scripts/layers.toml) enforces that
# with no allowlist.
add_library(deluge_serialization STATIC parse_xml.cpp parse_json.cpp semver.cpp firmware_version.cpp display_version.cpp write_json.cpp json_escape.cpp
            schema/value_writer.cpp schema/value_reader.cpp schema/walk_context.cpp schema/plugin_node.cpp
            schema/traversal.cpp schema/dump.cpp)
# Module interfaces. CMake scans these, and the sources that import a module set CXX_SCAN_FOR_MODULES themselves: the
# libraries build as unity builds, which a scanned source leaves.
target_sources(deluge_serialization PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
               display_version.cppm)
set_source_files_properties(display_version.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
# Parsing and writing documents is load/save work, off the audio path.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_serialization)
# Headers are included as "serialization/..."; the include root is src/ (this directory's parent).
target_include_directories(deluge_serialization PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_serialization PUBLIC cxx_std_23)
# A module's importers must build at the standard it was built at, so the library takes the project's.
set_target_properties(deluge_serialization PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_serialization)

# The release version (serialization/release_version.h), from the enclosing project's version and RELEASE_TYPE, at
# configure time only (cmake/release_version.cmake).
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/release_version.cmake)
deluge_configure_release_version(${CMAKE_CURRENT_LIST_DIR}/release_version.h.in
                                 ${CMAKE_CURRENT_BINARY_DIR}/generated/serialization/release_version.h)
target_include_directories(deluge_serialization PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/generated)
