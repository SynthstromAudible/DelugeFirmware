# deluge_instruments_float: the float instrument (L3) over the float voice pool and its engine rows.
add_library(deluge_instruments_float STATIC rows/tone_codec.cpp rows/warp_row.cpp rows/wfm_row.cpp rows/resonator_row.cpp
                                          drawing/warp_drawing.cpp drawing/wfm_drawing.cpp drawing/resonator_drawing.cpp)
target_include_directories(deluge_instruments_float PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
target_compile_features(deluge_instruments_float PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_instruments_float PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                   CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_instruments_float PUBLIC deluge_plugin deluge_serialization deluge_synth
                      deluge_instruments_modern_matrix
                      deluge_instruments_modern_audio deluge_instruments_modern_state)
# A layer's post-sum slot chain: effects::SlotChain and the slot kinds.
target_link_libraries(deluge_instruments_float PUBLIC deluge_effects)
target_compile_options(deluge_instruments_float PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_instruments_float)
