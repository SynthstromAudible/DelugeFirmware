//! Channel names as a level command names them: the FNV-1a hash a channel's record carries.

/// FNV-1a (32-bit) of a channel's name: the hash its `.deluge.channels` record carries and a host's level command
/// names it by. The device crate, `deluge.base.site` and `tools/deluge_events.py` compute the same.
pub const fn channel_hash(name: &[u8]) -> u32 {
    let mut hash = 0x811c_9dc5_u32;
    let mut i = 0;
    while i < name.len() {
        hash ^= name[i] as u32;
        hash = hash.wrapping_mul(0x0100_0193);
        i += 1;
    }
    hash
}

#[cfg(test)]
mod tests {
    use super::channel_hash;

    #[test]
    fn the_hash_is_fnv1a_32() {
        assert_eq!(channel_hash(b""), 0x811c_9dc5);
        assert_eq!(channel_hash(b"a"), 0xe40c_292c);
        assert_eq!(channel_hash(b"rust"), 0x1d3f_bde7);
        assert_eq!(channel_hash(b"storage"), 0x01ca_9a66);
        assert_eq!(channel_hash(b"memory"), 0x84e9_f1ae);
        assert_eq!(channel_hash(b"stream_bench"), 0xde8a_396c);
    }
}
