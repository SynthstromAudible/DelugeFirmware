# Runs PROGRAM (under EMULATOR, its words joined by |, when one is given) and writes what it prints to OUTPUT; fails
# when it fails.
string(REPLACE "|" ";" emulator "${EMULATOR}")
get_filename_component(directory ${OUTPUT} DIRECTORY)
file(MAKE_DIRECTORY ${directory})
execute_process(COMMAND ${emulator} ${PROGRAM} OUTPUT_FILE ${OUTPUT} RESULT_VARIABLE result)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "${PROGRAM} failed (${result})")
endif()
