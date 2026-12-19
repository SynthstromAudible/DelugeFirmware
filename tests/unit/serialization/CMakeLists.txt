# Specs for src/serialization/.
deluge_specs_driver(serialization_specs TREES host arm SOURCES schema/allocation_count.cpp LIBRARIES deluge_serialization
                    DEFINITIONS DELUGE_TESTS_ROOT="${CMAKE_CURRENT_LIST_DIR}/../..")
