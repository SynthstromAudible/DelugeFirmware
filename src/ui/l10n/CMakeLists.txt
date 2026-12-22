# deluge_ui_l10n: deluge.ui.l10n, the strings the UI shows (TextId, Catalog, Locale), with the TextId module
# (deluge.ui.l10n.id) and the English table generated from catalog/english.json by generate.py. Depends on nothing but the standard library and
# board_config.h (the tables' SDRAM placement). Rules: README.md; scripts/layers.toml, the ui-l10n library.
if(NOT Python_EXECUTABLE)
  find_package(Python REQUIRED COMPONENTS Interpreter)
endif()

set(_l10n_generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(_l10n_generate
    ${Python_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/generate.py
    --catalog ${CMAKE_CURRENT_LIST_DIR}/catalog/english.json
    --legacy-names ${CMAKE_CURRENT_LIST_DIR}/catalog/legacy_names.json --legacy-aliases
    --out-dir ${_l10n_generated})
# Configure reads every module unit's declaration (cmake/deluge_std_module.cmake), so the generated files exist from
# the configure on; the build's command below keeps them current.
execute_process(COMMAND ${_l10n_generate} RESULT_VARIABLE _l10n_generated_result)
if(NOT _l10n_generated_result EQUAL 0)
  message(FATAL_ERROR "src/ui/l10n/generate.py failed (${_l10n_generated_result})")
endif()
# The generator rewrites a file only when its text changes. The texts live in english_table.cpp, an implementation
# unit no other unit imports, so a text edit rebuilds that one object; id.cppm changes only when the keys do, and only
# then does everything that names an id rebuild. The stamp is what ninja tracks.
add_custom_command(
  OUTPUT ${_l10n_generated}/generate.stamp
  BYPRODUCTS ${_l10n_generated}/id.cppm ${_l10n_generated}/english_table.cpp
  COMMAND ${_l10n_generate}
  COMMAND ${CMAKE_COMMAND} -E touch ${_l10n_generated}/generate.stamp
  DEPENDS ${CMAKE_CURRENT_LIST_DIR}/generate.py ${CMAKE_CURRENT_LIST_DIR}/catalog/english.json
          ${CMAKE_CURRENT_LIST_DIR}/catalog/legacy_names.json
  COMMENT "Generating deluge.ui.l10n's ids and English table"
  VERBATIM
)
add_custom_target(deluge_ui_l10n_generated DEPENDS ${_l10n_generated}/generate.stamp)

add_library(deluge_ui_l10n STATIC locale.cpp ${_l10n_generated}/english_table.cpp)
add_dependencies(deluge_ui_l10n deluge_ui_l10n_generated)
target_sources(deluge_ui_l10n PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}/.. ${_l10n_generated} FILES
    ${CMAKE_CURRENT_LIST_DIR}/../l10n.cppm
    catalog.cppm
    locale.cppm
    ${_l10n_generated}/id.cppm
)
target_compile_features(deluge_ui_l10n PUBLIC cxx_std_23)
target_include_directories(deluge_ui_l10n PUBLIC ${SHARED_INCLUDE})
target_compile_options(deluge_ui_l10n PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_l10n)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_ui_l10n)
if(NOT DELUGE_HOST AND NOT DEFINED DELUGE_TEST_TREE)
  # The device runs this library's code from SDRAM, placed by its archive (src/platform/device/linker/
  # sdram_sections.x), so its objects must reach the link native, as the legacy strings library's do.
  target_compile_options(deluge_ui_l10n PRIVATE -fno-lto)
endif()
