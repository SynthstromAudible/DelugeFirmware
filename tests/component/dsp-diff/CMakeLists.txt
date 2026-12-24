# dsp-diff: the portable DSP primitives (dsp_diff.cpp) at -O0 and -O2, each run by a ctest that writes what it prints
# to <tree>/dsp-diff/dsp_diff-<level>.txt, for compare.py to diff against the other tree's. Both the host tree (the
# portable branches, NEON through SIMDe) and the ARM tree (the A9's fast paths, under qemu) add this directory. The
# programs are out of each tree's default build and the ctests labelled nightly, which the unit gates leave out: the
# dsp-diff gate builds and runs them (its test-host and test-arm products).
foreach(level O0 O2)
  set(target dsp_diff_${level})
  add_executable(${target} EXCLUDE_FROM_ALL dsp_diff.cpp)
  # The firmware's signed char, at this level whatever the tree's own.
  target_compile_options(${target} PRIVATE -fsigned-char -${level})
  target_include_directories(${target} PRIVATE
    ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/tests)
  deluge_test_neon(${target})
  # The raw word helpers (unit/dsp/raw_words.h) are written over deluge.base.numeric's high-word multiplies and limits.
  target_link_libraries(${target} PRIVATE deluge_base_numeric)
  # The emulator a cross-built tree runs its binaries under, its words joined by | to pass as one -D value.
  string(REPLACE ";" "|" emulator "${CMAKE_CROSSCOMPILING_EMULATOR}")
  add_test(NAME ${target}
           COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${target}> "-DEMULATOR=${emulator}"
                   -DOUTPUT=${CMAKE_BINARY_DIR}/dsp-diff/dsp_diff-${level}.txt -P ${CMAKE_CURRENT_LIST_DIR}/run_one.cmake)
  set_tests_properties(${target} PROPERTIES LABELS nightly)
endforeach()
