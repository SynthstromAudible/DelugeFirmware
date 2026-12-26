//! The header types the in-tree crates define in Rust.
//!
//! bindgen does not generate these. `sys` re-exports each crate's own type under the header's name
//! instead, so a crate's export and its generated declaration name the same Rust type and
//! `abi_pin!` can compare them. The header's own definition of each struct and enum is generated
//! separately, into `sys_layout`, for `abi_layout!` to check the crate's definition against.

use bindgen::Builder;

/// Structs: (header name, the Rust type `sys` binds it to). `sys_layout` keeps each one.
#[rustfmt::skip]
const STRUCTS: &[(&str, &str)] = &[
    ("DelugeOptionalF32", "deluge_audio_format::abi::DelugeOptionalF32"),
    ("DelugeAudioHeader", "deluge_audio_format::abi::DelugeAudioHeader"),
    ("DelugeAudioWindow", "deluge_audio_format::abi::DelugeAudioWindow"),
    ("DelugeAudioHeaderParser", "deluge_audio_format::abi::DelugeAudioHeaderParser"),
    ("DelugeStreamingFillContext", "deluge_storage_sample_fill::FillContext"),
    ("DelugeFileLocation", "deluge_storage_sample_fill::FileLocation"),
    ("StreamingFillDescriptor", "deluge_storage_sample_fill::StreamingFillDescriptor"),
    ("DelugeFrameWindow", "deluge_storage_sample_reader::abi::DelugeFrameWindow"),
    ("DelugePeak", "deluge_storage_sample_peaks::abi::DelugePeak"),
    ("DelugeMaybePeak", "deluge_storage_sample_peaks::abi::DelugeMaybePeak"),
    ("DelugePeaksColumn", "deluge_storage_sample_peaks::abi::DelugePeaksColumn"),
    ("DelugePeakKey", "deluge_storage_sample_peaks::abi::DelugePeakKey"),
    ("DelugeSidecarSection", "deluge_storage_sample_peaks::abi::DelugeSidecarSection"),
    ("DelugeSampleGeometry", "deluge_storage_sample_source::geometry::Geometry"),
    ("DelugeSampleRegion", "deluge_storage_sample_source::abi::DelugeSampleRegion"),
    ("DelugeSampleStreamGeometry", "deluge_storage_stream::DelugeSampleStreamGeometry"),
    ("DelugeFileIdentity", "deluge_storage_stream::DelugeFileIdentity"),
    ("DelugeResourceStats", "deluge_storage_resource::manager::Stats"),
    ("DelugeBuildIdentity", "deluge_platform_build_identity::DelugeBuildIdentity"),
    ("DelugeStat", "crate::trace::stats::DelugeStat"),
];

/// Enums, likewise. `sys_layout` generates each as a Rust enum, so `abi_layout!` can match on its
/// variants.
#[rustfmt::skip]
const ENUMS: &[(&str, &str)] = &[
    ("DelugeReadHint", "deluge_storage_sample_reader::reader::ReadHint"),
    ("DelugeLoadMode", "deluge_storage_sample_reader::reservation::LoadMode"),
    ("DelugeRegionState", "deluge_storage_sample_source::abi::DelugeRegionState"),
];

/// Opaque handles, which have no layout to keep.
#[rustfmt::skip]
const OPAQUE: &[(&str, &str)] = &[
    // Several crates pass the manager through without owning it, so they all see it untyped.
    ("DelugeResource", "core::ffi::c_void"),
    ("DelugePeakIndex", "deluge_storage_sample_peaks::abi::DelugePeakIndex"),
    ("DelugePeaksTake", "deluge_storage_sample_peaks::abi::DelugePeaksTake"),
    ("DelugeSampleReader", "deluge_storage_sample_reader::abi::DelugeSampleReader"),
    ("DelugeSampleReservation", "deluge_storage_sample_reader::reservation::DelugeSampleReservation"),
    ("DelugeSampleSource", "deluge_storage_sample_source::abi::DelugeSampleSource"),
    ("DelugeStreamBacking", "deluge_storage_sample_source::abi::DelugeStreamBacking"),
    ("DelugeChunkBacking", "deluge_storage_sample_fill::chunk::DelugeChunkBacking"),
];

/// Opaque handles from the crate only the device build depends on (as `fs_alloc`).
#[rustfmt::skip]
const DEVICE_OPAQUE: &[(&str, &str)] = &[
    ("DelugeHeap", "fs_alloc::DelugeHeap"),
    ("DelugeSlab", "fs_alloc::slab::DelugeSlab"),
];

/// Structs from the crates only the host app depends on (the event renderer its log sink calls, and the format).
#[rustfmt::skip]
const HOST_STRUCTS: &[(&str, &str)] = &[
    ("DelugeEventsSite", "deluge_events_decode::abi::DelugeEventsSite"),
    ("DelugeEventsValue", "deluge_events_decode::abi::DelugeEventsValue"),
    ("DelugeEventsDeviceSite", "deluge_events::site_record::Header"),
];

/// Binds each crate-defined header type to its crate's type in `sys`. An enum's constants go too:
/// bindgen types them as the enum, which is now a Rust enum, and `sys_layout` keeps their values.
pub fn bind_crate_types(mut builder: Builder, device: bool) -> Builder {
    let (device_only, host_only): (&[(&str, &str)], &[(&str, &str)]) = if device {
        (DEVICE_OPAQUE, &[])
    } else {
        (&[], HOST_STRUCTS)
    };
    for (header, rust) in STRUCTS
        .iter()
        .chain(ENUMS)
        .chain(OPAQUE)
        .chain(device_only)
        .chain(host_only)
    {
        builder = builder
            .blocklist_type(header)
            .blocklist_item(format!("{header}_.*"))
            .raw_line(format!(
                "#[allow(unused_imports)]\npub use {rust} as {header};"
            ));
    }
    builder
}

/// Restricts a builder to the header's own definitions of the crate-defined structs and enums, for
/// `sys_layout`.
pub fn crate_type_layouts(mut builder: Builder, device: bool) -> Builder {
    let host_only: &[(&str, &str)] = if device { &[] } else { HOST_STRUCTS };
    for (header, _) in STRUCTS.iter().chain(host_only) {
        builder = builder.allowlist_type(header);
    }
    for (header, _) in ENUMS {
        builder = builder.allowlist_type(header).rustified_enum(header);
    }
    builder
}
