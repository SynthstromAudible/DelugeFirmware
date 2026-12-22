//! Two log sites, built for the device target: their records in `.deluge.sites` are what
//! `tools/test_dlog_device_records.py` reads back.
#![no_std]

mod dlog_channels {
    dlog::channel!(probe);
}

/// The sites: argument types in two orders, a string, and a placeholder name.
pub fn probe(a: u32, b: i16, s: &str) {
    dlog::info!("probe", "a={} b={}", a, b);
    dlog::warn!("probe", "b={} a={count} s={}", b, a, s);
}
