# deluge_base_notify — the model→UI notification channel (spec C). A leaf: depends on nothing
# but the C++ standard library; [any]-safe raise/push, [task] drain/pop.
add_library(deluge_base_notify STATIC dirty_set.cpp notice_queue.cpp)
target_include_directories(deluge_base_notify PUBLIC ${SHARED_INCLUDE})
# See src/ui/gfx/CMakeLists.txt for what DELUGE_COMMON_COMPILE_OPTIONS carries and why it is PRIVATE.
target_compile_options(deluge_base_notify PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
set_target_properties(deluge_base_notify PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED YES)

include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_base_notify)
