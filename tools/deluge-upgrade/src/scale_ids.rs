//! The firmware's built-in scales by stable id, in the order a `disabledPresetScales` bit numbers them (bit n is the
//! n-th): `src/music/core/scales.cppm`'s `kBuiltInScaleDefs`, which `scripts/check_scale_ids.py` holds this table to.

/// The built-in scales' ids, bit 0 first.
pub const BUILT_IN_SCALE_IDS: [&str; 16] = [
    "major",
    "minor",
    "dorian",
    "phrygian",
    "lydian",
    "mixolydian",
    "locrian",
    "melodicMinor",
    "harmonicMinor",
    "hungarianMinor",
    "marva",
    "arabian",
    "wholeTone",
    "blues",
    "pentatonicMinor",
    "hirajoshi",
];
