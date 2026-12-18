# deluge_music: note sets, the preset scales, keys, scale mapping and note-length names; western/ holds the Western
# naming system (letters, spelling, chords). Standard library only (plus base/panic.h and the plugin/types sync
# words); scripts/check_layers.py (its library in scripts/layers.toml) enforces that.
add_library(deluge_music STATIC
    accidentals.cpp
    key.cpp
    key_change.cpp
    note_length.cpp
    pitch_class_set.cpp
    regroup.cpp
    scale_change.cpp
    scale_mapper.cpp
    scales.cpp
    western/accidental_display.cpp
    western/chords.cpp
    western/degree_letters.cpp
    western/spelling.cpp
)
# The module deluge.music: ../music.cppm, its primary interface beside this directory, re-exports every partition
# (scripts/check_module_layout.py holds the layout).
target_sources(deluge_music PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}/.. FILES
    ../music.cppm
    accidentals.cppm
    anchor_marker.cppm
    key.cppm
    key_change.cppm
    note_length.cppm
    pitch.cppm
    pitch_class_set.cppm
    regroup.cppm
    scale_change.cppm
    scale_mapper.cppm
    scales.cppm
    western/accidental_display.cppm
    western/chords.cppm
    western/degree_letters.cppm
    western/letter_mapping.cppm
    western/note_names.cppm
    western/spelling.cppm
)
# Scale and key queries run per gesture or per note-on, not per sample.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_music)
# Its own sources include base/ and plugin/ headers from src/ (this directory's parent).
target_include_directories(deluge_music PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_music PUBLIC cxx_std_23)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_music)
