# Specs for the serialization bench list's cases (src/deluge/bench/serialization_cases.cpp): the real decodes, which
# reach the project model, so they build apart from bench_specs (which holds a stand-in for them). The model's host
# hooks come from model_hooks_for_tests.cpp.
set(_app ${DELUGE_REPO_ROOT}/src/deluge)
deluge_specs_driver(bench_serialization_specs TREES host arm
  SOURCES ${_app}/bench/serialization_cases.cpp
          ${DELUGE_REPO_ROOT}/tests/support/mocks/model_hooks_for_tests.cpp
  LIBRARIES deluge_project
  INCLUDES ${_app} ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/tests/support/mocks)
