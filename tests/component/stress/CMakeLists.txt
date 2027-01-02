# The ThreadSanitizer stress binaries, built in tests/trees/tsan: each a ctest with any report fatal
# (TSAN_OPTIONS=halt_on_error=1), and a check that a binary carries TSan's runtime, so a clean run is a real negative.
set(_stress snapshot_primitive_stress sound_registry_stress retire_list_stress observation_stress)
# The row-list leg of the same binary: a melodic clip's rows, edited with no hold, the walker playing their tables
add_test(NAME row_list_stress COMMAND row_record_stress rows)
set_tests_properties(row_list_stress PROPERTIES ENVIRONMENT TSAN_OPTIONS=halt_on_error=1)
# Its kit leg: a kit's rows, inserted, moved and erased with no hold while the walker reads each row's params box
# through the tables, a deleted row's box freed only once the render has taken the table that drops it
add_test(NAME kit_row_list_stress COMMAND row_record_stress kit)
set_tests_properties(kit_row_list_stress PROPERTIES ENVIRONMENT TSAN_OPTIONS=halt_on_error=1)
# Its clip-record leg: a store of clip records written, restored and erased, the walker reading only the views staged
# from it, as the render reads a clip's view: W4's proof that the records' edits need no hold once the render writes none
add_test(NAME clip_record_stress COMMAND row_record_stress clips)
set_tests_properties(clip_record_stress PROPERTIES ENVIRONMENT TSAN_OPTIONS=halt_on_error=1)
foreach(name IN LISTS _stress)
  add_executable(${name} ${name}.cpp)
  target_include_directories(${name} PRIVATE ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/include)
  target_link_libraries(${name} PRIVATE Threads::Threads deluge_base_contract deluge_base_concurrency)
endforeach()
# The real OrderedPosVector with the app's real model hooks (model_hooks.cpp: the render exclusion and the heap, whose
# allocator the source stubs), and the real RenderingDrums against a stub SoundDrum (stubs/ comes first on the include
# path).
add_executable(container_exclusion_stress container_exclusion_stress.cpp
  ${DELUGE_REPO_ROOT}/src/deluge/model/instrument/rendering_drums.cpp
  ${DELUGE_REPO_ROOT}/src/deluge/model/project_bridge/model_hooks.cpp)
target_include_directories(container_exclusion_stress BEFORE PRIVATE ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_include_directories(container_exclusion_stress PRIVATE
  ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/include)
target_link_libraries(container_exclusion_stress PRIVATE etl::etl Threads::Threads deluge_base_numeric
  deluge_base_containers deluge_base_concurrency)
list(APPEND _stress container_exclusion_stress)
# The real ChunkedPosVector, a row's notes, edited with the render live under the app's real model hooks: their
# RowRecord edits exclude nothing, and a walker reads a share of the sequence through a Publication.
add_executable(row_record_stress row_record_stress.cpp
  ${DELUGE_REPO_ROOT}/src/deluge/model/project_bridge/model_hooks.cpp
  ${DELUGE_REPO_ROOT}/src/project/lane_write_scope.cpp)
target_include_directories(row_record_stress BEFORE PRIVATE ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_include_directories(row_record_stress PRIVATE
  ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/include)
target_link_libraries(row_record_stress PRIVATE etl::etl Threads::Threads deluge_base_numeric
  deluge_base_containers deluge_base_concurrency)
list(APPEND _stress row_record_stress)
# The real RecorderLists: recorders attached, detached and freed by the interaction tier while the render takes the
# requests and feeds what it has attached.
add_executable(recorder_lists_stress recorder_lists_stress.cpp)
target_include_directories(recorder_lists_stress PRIVATE ${DELUGE_REPO_ROOT}/src/deluge)
target_link_libraries(recorder_lists_stress PRIVATE Threads::Threads deluge_base_concurrency)
list(APPEND _stress recorder_lists_stress)
foreach(name IN LISTS _stress)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT TSAN_OPTIONS=halt_on_error=1)
  add_test(NAME ${name}_tsan_linked
           COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DBIN=$<TARGET_FILE:${name}>
                   -P ${CMAKE_CURRENT_LIST_DIR}/tsan_linked.cmake)
endforeach()
