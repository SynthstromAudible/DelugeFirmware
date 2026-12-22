# deluge_music: four modules in one-way order. deluge.music.core (pitches, note sets, the preset scales, keys, changes
# of scale by degree), deluge.music.western (the Western naming system over core), deluge.music.key_change (a clip's
# notes following a change of scale, over western) and deluge.music.note_length (note-length and sync names).
# scripts/check_layers.py (each module a library in scripts/layers.toml) holds the order.
add_library(deluge_music STATIC
    core/key.cpp
    core/pitch_class_set.cpp
    core/scale_change.cpp
    core/scale_mapper.cpp
    core/scales.cpp
    key_change/accidentals.cpp
    key_change/change.cpp
    key_change/regroup.cpp
    note_length/note_length.cpp
    western/accidental_display.cpp
    western/chords.cpp
    western/degree_letters.cpp
    western/spelling.cpp
)
# Each module's interface is <module>.cppm, its partitions under <module>/ (scripts/check_module_layout.py).
target_sources(deluge_music PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    core.cppm
    western.cppm
    key_change.cppm
    note_length.cppm
    core/key.cppm
    core/pitch.cppm
    core/pitch_class_set.cppm
    core/scale_change.cppm
    core/scale_mapper.cppm
    core/scales.cppm
    key_change/accidentals.cppm
    key_change/anchor_marker.cppm
    key_change/change.cppm
    key_change/regroup.cppm
    western/accidental_display.cppm
    western/chords.cppm
    western/degree_letters.cppm
    western/letter_mapping.cppm
    western/note_names.cppm
    western/note_text.cppm
    western/spelling.cppm
)
# Scale and key queries run per gesture or per note-on, not per sample.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_music)
# Its own sources include base/ and plugin/ headers from src/ (this directory's parent).
target_include_directories(deluge_music PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
# note_length reads the sync vocabulary in plugin/types, whose headers import deluge.base.numeric.fixed_point.
target_link_libraries(deluge_music PUBLIC deluge_plugin_types)
target_compile_features(deluge_music PUBLIC cxx_std_23)
target_link_libraries(deluge_music PUBLIC deluge_base_contract)
# western writes a note's octave with base/text's number formatter.
target_link_libraries(deluge_music PUBLIC deluge_base_text)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_music)
