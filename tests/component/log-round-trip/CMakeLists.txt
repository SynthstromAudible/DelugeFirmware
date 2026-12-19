# The log round trip's host half: the fixture in host form, its records as JSON (compare.py reads them). Out of the
# default build and labelled nightly like dsp-diff: the log-round-trip gate builds and runs it.
add_executable(log_round_trip_host EXCLUDE_FROM_ALL fixture.cpp host_main.cpp)
target_link_libraries(log_round_trip_host PRIVATE deluge_base_log)
add_test(NAME log_round_trip_host
         COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:log_round_trip_host>
                 -DOUTPUT=${CMAKE_BINARY_DIR}/log-round-trip/host.jsonl -P ${CMAKE_CURRENT_LIST_DIR}/run_to_file.cmake)
set_tests_properties(log_round_trip_host PROPERTIES LABELS nightly)
