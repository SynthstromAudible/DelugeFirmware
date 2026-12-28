# Specs for the modern instrument's render tier (src/instruments/modern/audio), against the standalone libraries only,
# so a hidden dependency on the app fails this build. Like the DSP specs, they assume the Linux host tree's NEON
# (SIMDe's portable path), and run on the A9 under qemu and on the host under UBSan as well.
if(DELUGE_TEST_TREE STREQUAL "host" AND NOT (UNIX AND NOT APPLE))
  return()
endif()
deluge_specs_driver(instruments_modern_audio_specs TREES host arm ubsan NEON
  LIBRARIES deluge_instruments_modern_audio deluge_instruments_modern_matrix
  INCLUDES ${DELUGE_REPO_ROOT}/tests/unit/dsp)
