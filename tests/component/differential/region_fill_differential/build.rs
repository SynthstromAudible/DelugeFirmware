//! Build script for the region-fill differential: it compiles no C++.
//!
//! The C++ reference slice (`harness_shim.cpp`, the fill's convert-then-stitch orchestration over plain buffers) is the
//! CMake library `region_fill_differential_cc`, which the host test tree builds over the app's conversion kernels. The
//! test links that tree's `region_fill` closure from the tree `DELUGE_CPP_TREE` names; see [`link_test_closure`].
use deluge_platform_host_link::link::link_test_closure;

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    link_test_closure("region_fill");
}
