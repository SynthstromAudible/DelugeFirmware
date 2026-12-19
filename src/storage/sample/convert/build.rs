//! Build script for `deluge_storage_sample_convert`: it compiles no C++.
//!
//! The shim the crate calls (`deluge_sc_*`, `shim.cpp` beside this file) is the CMake library
//! `deluge_storage_sample_convert_cc`. A final link (the device image, the host app) takes it from its own tree's link
//! closure, so this links nothing then. The crate's Cargo tests, and those of the crates above it, link the
//! `sample_convert` closure of the test tree `DELUGE_CPP_TREE` names (the registry's gates set it to build/test-host);
//! see [`link_test_closure`].
use deluge_platform_host_link::link::link_test_closure;

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    link_test_closure("sample_convert");
}
