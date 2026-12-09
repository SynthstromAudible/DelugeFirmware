//! Compiles the frozen legacy oracle (`oracle/`) into the crate. Host-only: nothing in the firmware depends on it.
use std::path::PathBuf;

fn main() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let oracle = manifest.join("oracle");
    for file in [
        "legacy.h",
        "legacy_midi.h",
        "legacy_receive.cpp",
        "legacy_send.cpp",
    ] {
        println!("cargo:rerun-if-changed={}", oracle.join(file).display());
    }
    cc::Build::new()
        .cpp(true)
        .std("c++23")
        .file(oracle.join("legacy_receive.cpp"))
        .file(oracle.join("legacy_send.cpp"))
        .include(&oracle)
        .warnings(true)
        .compile("midi_wire_legacy_oracle");
}
