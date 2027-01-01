# deluge_project — the project model: a song's persistent musical state as host data (deluge::project).
#
# Standalone: it depends only on the standalone libraries below (plus deluge.base.contract), and
# scripts/check_layers.py (its library in scripts/layers.toml) holds it to that with no allowlist. What a host supplies — the memory model
# containers use, its out-of-memory exception, and the edit guard around structural edits the render may observe —
# comes through the link-time hooks in model_memory.h and edit_guard.h.

file(GLOB_RECURSE deluge_project_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_LIST_DIR}/*.cpp
)

add_library(deluge_project STATIC ${deluge_project_SOURCES})
# deluge.project.transaction: the record versions one write replaced; deluge.project.change_feed: who follows them;
# deluge.project.retains and deluge.project.step_retain: what versions keep alive
target_sources(deluge_project PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/transaction.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/change_feed.cppm ${CMAKE_CURRENT_LIST_DIR}/retains.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/step_retain.cppm
                     # deluge.project.clip_places: each clip's place in the song
                     ${CMAKE_CURRENT_LIST_DIR}/clip_places.cppm
                     # deluge.project.row_order: a kit clip's rows in order
                     ${CMAKE_CURRENT_LIST_DIR}/row_order.cppm
                     # deluge.project.takes: what each recording pass began
                     ${CMAKE_CURRENT_LIST_DIR}/takes.cppm)
# The model's codecs and edits run on the UI tier, off the audio path.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_project)
# Except the lane cursor, which plays every automated param on the audio path, and the note sequence the render walks
# (note_sequence.h): they build at the speed level the rest of
# playback builds at (docs/dev/image_size.md), the later -O2 overriding the target's -Oz.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
  set_property(SOURCE ${CMAKE_CURRENT_LIST_DIR}/lane_play.cpp ${CMAKE_CURRENT_LIST_DIR}/note_sequence.cpp APPEND PROPERTY COMPILE_OPTIONS
                                                                "$<$<CONFIG:Release,RelWithDebInfo>:-O2>")
endif()

# Headers are included as "project/..."; the include root is src/ (this directory's parent).
target_include_directories(deluge_project PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_project PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_project PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                  CXX_EXTENSIONS ON)
endif()

target_link_libraries(deluge_project PUBLIC deluge_plugin_types deluge_plugin deluge_serialization deluge_music
                                            deluge_note_devices_arp deluge_base_numeric deluge_base_text)

target_compile_options(deluge_project PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_project)
