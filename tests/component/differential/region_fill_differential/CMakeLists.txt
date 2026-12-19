# region_fill_differential_cc: the C++ reference slice the region-fill differential calls (harness_shim.cpp), built in
# the host test tree over the app's conversion kernels. The crate's Cargo test links it from there, as the tree's
# region_fill link closure (its build.rs, DELUGE_CPP_TREE).
add_library(region_fill_differential_cc STATIC EXCLUDE_FROM_ALL harness_shim.cpp)
target_link_libraries(region_fill_differential_cc PUBLIC deluge_storage_audio_stream_kernels)
deluge_test_neon(region_fill_differential_cc)
