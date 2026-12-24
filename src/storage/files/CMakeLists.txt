# deluge_storage_files — deluge.storage.files.*: what the browser, the loaders and the savers share about the card's
# files. name_order: the browser's order of names. Imports base/text.
add_library(deluge_storage_files STATIC)
target_sources(deluge_storage_files PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    name_order.cppm
)
target_sources(deluge_storage_files PRIVATE name_order.cpp)
target_compile_features(deluge_storage_files PUBLIC cxx_std_23)
target_link_libraries(deluge_storage_files PUBLIC deluge_base_text)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_storage_files)
