# Specs for the edits' recording slot (src/deluge/model/edits/recording.cpp): the interaction tier's open transaction,
# over the model library alone. The model's host hooks come from model_hooks_for_tests.cpp.
deluge_specs_driver(edits_recording_specs TREES host
  SOURCES ${DELUGE_REPO_ROOT}/tests/support/mocks/model_hooks_for_tests.cpp
          ${DELUGE_REPO_ROOT}/src/deluge/model/edits/recording.cpp
  LIBRARIES deluge_project deluge_instruments_classic deluge_host_chains deluge_effects
  INCLUDES ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/tests/support/mocks)
