//! The device-form call-site record's header (`DelugeEventsDeviceSite`, `deluge_base_events.h`): what
//! `deluge.base.site`'s asm writes into `.deluge.sites`.

/// The record header, field for field as the C header declares it.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Header {
    pub at: u32,
    pub kind: u8,
    pub level: u8,
    pub arg_count: u8,
    pub channel_len: u8,
    pub format_len: u16,
    pub flags: u16,
}

/// `flags`' bit for a record that carries its source location after its format: at the next 2-byte boundary the
/// file's length (u16) and the file, then at the next 4-byte boundary the line (u32).
pub const HAS_LOCATION: u16 = 1;

/// The header's size: the type codes start here.
pub const HEADER_SIZE: usize = 12;

impl Header {
    /// The header at the start of @p bytes; None when they are shorter than one.
    pub fn read(bytes: &[u8]) -> Option<Self> {
        let b = bytes.get(..HEADER_SIZE)?;
        Some(Self {
            at: u32::from_le_bytes([b[0], b[1], b[2], b[3]]),
            kind: b[4],
            level: b[5],
            arg_count: b[6],
            channel_len: b[7],
            format_len: u16::from_le_bytes([b[8], b[9]]),
            flags: u16::from_le_bytes([b[10], b[11]]),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_header_reads_the_fields_in_c_order() {
        let bytes = [0x10, 0x20, 0x30, 0x40, 1, 2, 3, 5, 7, 0, 0, 0];
        let h = Header::read(&bytes).unwrap();
        assert_eq!(
            h,
            Header {
                at: 0x4030_2010,
                kind: 1,
                level: 2,
                arg_count: 3,
                channel_len: 5,
                format_len: 7,
                flags: 0
            }
        );
        assert_eq!(core::mem::size_of::<Header>(), HEADER_SIZE);
        assert_eq!(core::mem::offset_of!(Header, format_len), 8);
    }
}
