# deluge_serialization: the format-agnostic document tree (Value), the XML and JSON parsers that build it, and the
# firmware version a document records.
# Standard library only (plus the base contract); scripts/check_layers.py (its library in scripts/layers.toml) enforces that
# with no allowlist.
add_library(deluge_serialization STATIC value/tree.cpp parse_xml.cpp parse_json.cpp version/semver.cpp version/firmware.cpp version/display.cpp write_json.cpp json/escape.cpp
            schema/value_writer.cpp schema/value_reader.cpp json/writer.cpp json/reader.cpp schema/walk_context.cpp schema/plugin_node.cpp
            schema/traversal.cpp schema/dump.cpp)
# Module interfaces.
target_sources(deluge_serialization PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
               value.cppm value/tree.cppm value/source.cppm value/sink.cppm
               schema.cppm schema/function_ref.cppm schema/reader.cppm schema/writer.cppm schema/report.cppm schema/walk_context.cppm schema/extras.cppm
               schema/descriptor.cppm schema/typed_ops.cppm schema/scalars.cppm schema/containers.cppm schema/fields.cppm schema/lookup.cppm schema/hex_bytes.cppm
               schema/raw_word.cppm schema/traversal.cppm schema/plugin_node.cppm schema/codec.cppm schema/dump.cppm
               json.cppm json/reader.cppm json/writer.cppm json/codec.cppm json/escape.cppm
               version.cppm version/semver.cppm version/firmware.cppm version/display.cppm)
# Parsing and writing documents is load/save work, off the audio path.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_serialization)
# Headers are included as "serialization/..."; the include root is src/ (this directory's parent).
target_include_directories(deluge_serialization PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_serialization PUBLIC cxx_std_23)
target_link_libraries(deluge_serialization PUBLIC deluge_base_contract deluge_base_text)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_serialization)

# The release version (serialization/release_version.h), from the enclosing project's version and RELEASE_TYPE, at
# configure time only (cmake/release_version.cmake).
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/release_version.cmake)
deluge_configure_release_version(${CMAKE_CURRENT_LIST_DIR}/release_version.h.in
                                 ${CMAKE_CURRENT_BINARY_DIR}/generated/serialization/release_version.h)
target_include_directories(deluge_serialization PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/generated)
