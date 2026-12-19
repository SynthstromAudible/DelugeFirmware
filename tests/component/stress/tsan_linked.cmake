# Fails unless BIN (listed with NM) links ThreadSanitizer's runtime: a stress binary built without it would pass every
# run having checked nothing.
execute_process(COMMAND ${NM} ${BIN} OUTPUT_VARIABLE symbols RESULT_VARIABLE result)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "${NM} ${BIN} failed (${result})")
endif()
string(FIND "${symbols}" "__tsan" found)
if(found EQUAL -1)
  message(FATAL_ERROR "${BIN} has no __tsan symbols: it is not built with ThreadSanitizer")
endif()
