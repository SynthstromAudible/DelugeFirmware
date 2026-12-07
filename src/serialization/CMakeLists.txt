# deluge_serialization: the format-agnostic document tree (Value), the XML and JSON parsers that build it, and the
# firmware version a document records.
# Standard library only (plus base/panic.h); scripts/check_layers.py (its library in scripts/layers.toml) enforces that
# with no allowlist.
add_library(deluge_serialization STATIC parse_xml.cpp parse_json.cpp semver.cpp firmware_version.cpp display_version.cpp write_json.cpp
            schema/value_writer.cpp schema/value_reader.cpp schema/walk_context.cpp schema/plugin_node.cpp
            schema/traversal.cpp schema/dump.cpp)
# Parsing and writing documents is load/save work, off the audio path.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_serialization)
# Headers are included as "serialization/..."; the include root is src/ (this directory's parent).
target_include_directories(deluge_serialization PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_serialization PUBLIC cxx_std_23)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_serialization)

# The release version (serialization/release_version.h), from the enclosing project's version and RELEASE_TYPE, at
# configure time only: no git, so no commit rebuilds anything. A tree with no project version reports 0.0.0, and one
# with no RELEASE_TYPE (the host sim, the spec trees) has no prerelease and is not a release.
foreach(part MAJOR MINOR PATCH)
  if("${PROJECT_VERSION_${part}}" STREQUAL "")
    set(RELEASE_VERSION_${part} 0)
  else()
    set(RELEASE_VERSION_${part} ${PROJECT_VERSION_${part}})
  endif()
endforeach()
if(RELEASE_TYPE STREQUAL "release")
  set(RELEASE_IS_RELEASE true)
  set(RELEASE_PRERELEASE "")
elseif(DEFINED RELEASE_TYPE AND NOT RELEASE_TYPE STREQUAL "")
  set(RELEASE_IS_RELEASE false)
  set(RELEASE_PRERELEASE "-${RELEASE_TYPE}")
else()
  set(RELEASE_IS_RELEASE false)
  set(RELEASE_PRERELEASE "")
endif()
configure_file(release_version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/serialization/release_version.h @ONLY)
target_include_directories(deluge_serialization PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/generated)
