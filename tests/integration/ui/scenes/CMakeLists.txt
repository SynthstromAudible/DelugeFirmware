# The scenes' specs, linked into the host app and run one file per process by golden_vt_render's scenes_spec
# scenario (tests/integration/scenarios/scenes_spec_scenario.cpp). The entry table is generated from the files present:
# a spec file's id is its path here without the extension, and its entry the id with '/' as '_'.
FetchContent_MakeAvailable(CppSpec)

file(GLOB_RECURSE _scenes_specs CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/*_spec.cpp)
set(_spec_sources "")
set(_decls "")
set(_rows "")
foreach(_spec IN LISTS _scenes_specs)
  cmake_path(REMOVE_EXTENSION _spec OUTPUT_VARIABLE _id)
  string(REPLACE "/" "_" _fn "${_id}")
  list(APPEND _spec_sources ${_spec})
  string(APPEND _decls "int ${_fn}(int, char**);\n")
  string(APPEND _rows "    {\"${_id}\", &${_fn}},\n")
endforeach()
configure_file(${CMAKE_CURRENT_LIST_DIR}/entries.cpp.in ${CMAKE_CURRENT_BINARY_DIR}/entries.cpp @ONLY)

# The examples' shared support: the screensaver oracles and the harness's state-line writer.
set(_support_sources
    support/oracle_rainfall.cpp
    support/oracle_starfield.cpp
    ${REPO_ROOT}/tests/harness/snapshot.cpp)

if(NOT TARGET deluge_ui_scenes_fakes)
  add_subdirectory(${REPO_ROOT}/tests/support/ui/scenes ${CMAKE_CURRENT_BINARY_DIR}/scenes_fakes)
endif()

add_library(deluge_ui_scenes_spec STATIC ${_spec_sources} ${_support_sources} ${CMAKE_CURRENT_BINARY_DIR}/entries.cpp)
target_link_libraries(deluge_ui_scenes_spec PRIVATE deluge_app deluge_ui_scenes deluge_ui_scenes_fakes c++spec)
# The specs that import a C++ module.
set_source_files_properties(menu_scene_spec.cpp ports_contract_spec.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
target_include_directories(deluge_ui_scenes_spec PUBLIC ${CMAKE_CURRENT_LIST_DIR})
target_include_directories(deluge_ui_scenes_spec PRIVATE ${REPO_ROOT}/tests)
target_compile_definitions(deluge_ui_scenes_spec PRIVATE
    DELUGE_REPO_ROOT="${REPO_ROOT}"
    UI_SCRIPTS_DIR="${REPO_ROOT}/tests/ui-scripts/shell"
    UI_GOT_DIR="${CMAKE_BINARY_DIR}/got"
    # where the app library's objects are, for the specs that check what a host file links against
    DELUGE_APP_OBJECT_DIR="$<TARGET_PROPERTY:deluge_app,BINARY_DIR>/CMakeFiles/deluge_app.dir")
include(${REPO_ROOT}/tests/support/cmake/golden.cmake)
deluge_golden_root(deluge_ui_scenes_spec)
set_target_properties(deluge_ui_scenes_spec PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED YES)
