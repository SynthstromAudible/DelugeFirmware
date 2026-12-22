# Specs for the Deluge instrument (src/instruments/classic), built against the standalone libraries' include roots only,
# so a hidden dependency on the app fails this build.
deluge_specs_driver(instruments_classic_specs TREES host arm
  LIBRARIES deluge_instruments_classic
  INCLUDES ${DELUGE_REPO_ROOT}/tests/support/mocks)
