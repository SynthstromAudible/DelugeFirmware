# Specs for the modern instrument's render tier (src/instruments/modern/audio), against the standalone libraries only,
# so a hidden dependency on the app fails this build.
deluge_specs_driver(instruments_modern_audio_specs TREES host arm NEON
  LIBRARIES deluge_instruments_modern_matrix
  INCLUDES ${DELUGE_REPO_ROOT}/tests/unit/dsp)
