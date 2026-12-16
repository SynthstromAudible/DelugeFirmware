# Specs for src/serialization/.
deluge_specs_driver(serialization_specs TREES host arm LIBRARIES deluge_serialization)
# The specs that import a C++ module.
set_source_files_properties(display_version_spec.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
