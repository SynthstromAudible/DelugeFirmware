# Specs for the dependency-free base library (src/base). function_ref_spec and the contract specs (which match a
# violation's rendered message, and the host tree alone links the renderer) run on the host only; the division helpers'
# specs run on the ARM tree too, which has neither the spec library nor the MIDI library. The ubsan tree builds them
# all with the sanitizer's checks on, the base library with them (number_format_spec's most negative number).
set(_base_spec_libraries "")
if(DELUGE_TEST_TREE STREQUAL "host")
  set(_base_spec_libraries deluge_spec deluge_midi)
endif()
deluge_specs_driver(base_specs TREES host arm ubsan ONLY_HOST function_ref_spec.cpp contract/backtrace_spec.cpp contract/contract_checks_spec.cpp
  containers/fixed_vector_contract_spec.cpp text/number_format_contract_spec.cpp text/hex_contract_spec.cpp
  LIBRARIES ${_base_spec_libraries} deluge_base deluge_base_numeric deluge_base_containers deluge_base_concurrency deluge_base_text
    deluge_base_contract
  INCLUDES ${DELUGE_REPO_ROOT}/src)
