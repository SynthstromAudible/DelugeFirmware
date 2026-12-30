# Specs for the history's API (src/commands), over a step store of their own. The model's host hooks come from
# model_hooks_for_tests.cpp.
deluge_specs_driver(commands_specs TREES host
  SOURCES ${DELUGE_REPO_ROOT}/tests/support/mocks/model_hooks_for_tests.cpp
  LIBRARIES deluge_commands deluge_project deluge_instruments_classic deluge_host_chains deluge_effects
  INCLUDES ${DELUGE_REPO_ROOT}/tests/support/mocks)
