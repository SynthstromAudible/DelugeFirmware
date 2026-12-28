# Specs for the modern instrument (src/instruments/modern): its state, its glue and the instrument over its render tier,
# against the standalone libraries only, so a hidden dependency on the app fails this build. The render tier's own
# specs are audio/'s program.
deluge_specs_driver(instruments_modern_specs TREES host arm NEON
  LIBRARIES deluge_instruments_modern deluge_resources
  INCLUDES ${DELUGE_REPO_ROOT}/tests/unit/dsp ${DELUGE_REPO_ROOT}/tests/unit/plugin/clap)
# The instrument's libraries keep their warning set to themselves, as Robin's do; its specs take it as Robin's specs do.
if(TARGET instruments_modern_specs)
  target_compile_options(instruments_modern_specs PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
endif()
