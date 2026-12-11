# Specs for the float instrument (src/instruments/float), against the standalone libraries only, so a hidden
# dependency on the app fails this build.
deluge_specs_driver(instruments_float_specs TREES host arm NEON
  LIBRARIES deluge_instruments_float deluge_resources
  INCLUDES ${DELUGE_REPO_ROOT}/tests/unit/dsp ${DELUGE_REPO_ROOT}/tests/unit/plugin/clap)
