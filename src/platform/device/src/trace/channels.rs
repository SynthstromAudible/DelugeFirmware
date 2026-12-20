//! Channel records and the level commands that reach them. The C++ channels' records and the Rust log backend's one
//! `rust` channel lie in `.deluge.channels`, between the linker's start and end symbols; a host names a channel by
//! the FNV-1a hash of its name and sets its level there.

use core::sync::atomic::{AtomicU8, Ordering};

/// The level that silences a channel.
pub const OFF: u8 = 5;

/// FNV-1a (32-bit) of a channel's name, as `deluge.base.site`, the decoder and the host tools compute it.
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

/// A channel's record (`DelugeEventsChannel`): its name's hash and its runtime level.
#[repr(C)]
pub struct ChannelRecord {
    pub hash: u32,
    pub level: *const AtomicU8,
}

// SAFETY: the record itself is never written; the level it points at is an atomic.
unsafe impl Sync for ChannelRecord {}

/// Sets the level of every record in @p records with @p hash to @p level (at most OFF); the number set.
pub fn set_level(records: &[ChannelRecord], hash: u32, level: u8) -> usize {
    let level = level.min(OFF);
    let mut set = 0;
    for r in records.iter().filter(|r| r.hash == hash) {
        // SAFETY: a record's level points at an atomic byte that outlives the records.
        unsafe { (*r.level).store(level, Ordering::Relaxed) };
        set += 1;
    }
    set
}

/// The level of the `rust` channel, which gates every Rust `log` call: debug until a host says otherwise.
pub static RUST_LEVEL: AtomicU8 = AtomicU8::new(1);

#[cfg(target_os = "none")]
#[used]
#[unsafe(link_section = ".deluge.channels")]
static RUST_CHANNEL: ChannelRecord = ChannelRecord {
    hash: channel_hash(b"rust"),
    level: &RUST_LEVEL,
};

/// Every channel record in the image; none in a host build.
pub fn records() -> &'static [ChannelRecord] {
    #[cfg(target_os = "none")]
    {
        unsafe extern "C" {
            static __deluge_channels_start: ChannelRecord;
            static __deluge_channels_end: ChannelRecord;
        }
        // SAFETY: the linker script places only records, each one pointer-aligned, between the two symbols.
        unsafe {
            let start = &raw const __deluge_channels_start;
            let end = &raw const __deluge_channels_end;
            core::slice::from_raw_parts(start, end.offset_from(start) as usize)
        }
    }
    #[cfg(not(target_os = "none"))]
    {
        &[]
    }
}

/// Sets every channel named by @p hash to @p level; the number of records set.
pub fn set(hash: u32, level: u8) -> usize {
    set_level(records(), hash, level)
}

/// Parses a level line, `L <hash, hex> <level 0..=5>`: the command a host writes on RTT down 0.
pub fn parse_line(line: &str) -> Option<(u32, u8)> {
    let mut f = line.trim_end_matches(['\r', '\n']).split(' ');
    if f.next()? != "L" {
        return None;
    }
    let hash = u32::from_str_radix(f.next()?, 16).ok()?;
    let level: u8 = f.next()?.parse().ok()?;
    (level <= OFF && f.next().is_none()).then_some((hash, level))
}

/// Sets the level and says so in a CHANNEL-LEVEL event, which a host waits for to know its command arrived. The
/// event is an info record on the `rust` channel, so with `rust` above info (this command's own level included) the
/// answer is not sent.
pub fn apply(hash: u32, level: u8) {
    let records = set(hash, level);
    log::info!(target: "deluge::log", "CHANNEL-LEVEL hash={hash:08x} level={level} records={records}");
}

/// Down 0 in an image without the rig harness: the host's level lines and nothing else.
#[cfg(all(target_os = "none", feature = "rtt", not(feature = "rig-harness")))]
mod input {
    use core::cell::RefCell;

    use critical_section::Mutex;
    use embassy_time::{Duration, Timer};

    /// The longest line kept: `L`, a space, eight hex digits, a space, a digit, as the host tools write it. A longer
    /// line is dropped whole.
    const MAX_LINE: usize = 16;

    static DOWN: Mutex<RefCell<Option<rtt_target::DownChannel>>> = Mutex::new(RefCell::new(None));

    /// Hands over down 0, once RTT is set up.
    pub fn set_input_channel(channel: rtt_target::DownChannel) {
        critical_section::with(|cs| *DOWN.borrow_ref_mut(cs) = Some(channel));
    }

    /// Polls down 0 (RTT has no interrupt for host writes) and applies each level line; other lines are ignored.
    #[embassy_executor::task]
    pub async fn level_task() {
        let mut line: heapless::String<MAX_LINE> = heapless::String::new();
        let mut too_long = false;
        loop {
            Timer::after(Duration::from_millis(50)).await;
            let mut buf = [0u8; 32];
            let n = critical_section::with(|cs| {
                DOWN.borrow_ref_mut(cs)
                    .as_mut()
                    .map_or(0, |d| d.read(&mut buf))
            });
            for &b in &buf[..n] {
                if b == b'\n' {
                    if let Some((hash, level)) =
                        (!too_long).then(|| super::parse_line(&line)).flatten()
                    {
                        super::apply(hash, level);
                    }
                    line.clear();
                    too_long = false;
                } else if !b.is_ascii() || line.push(b as char).is_err() {
                    too_long = true;
                }
            }
        }
    }
}

#[cfg(all(target_os = "none", feature = "rtt", not(feature = "rig-harness")))]
pub use input::{level_task, set_input_channel};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_hash_is_fnv1a_32() {
        assert_eq!(channel_hash(b""), 0x811c_9dc5);
        assert_eq!(channel_hash(b"a"), 0xe40c_292c);
        assert_eq!(channel_hash(b"rust"), 0x1d3f_bde7);
        assert_eq!(channel_hash(b"storage"), 0x01ca_9a66);
        assert_eq!(channel_hash(b"memory"), 0x84e9_f1ae);
    }

    #[test]
    fn setting_a_hash_sets_every_record_with_it_and_no_other() {
        let (a, b, c) = (AtomicU8::new(1), AtomicU8::new(1), AtomicU8::new(1));
        let records = [
            ChannelRecord { hash: 7, level: &a },
            ChannelRecord { hash: 9, level: &b },
            ChannelRecord { hash: 7, level: &c },
        ];
        assert_eq!(set_level(&records, 7, 3), 2);
        let levels = [&a, &b, &c].map(|l| l.load(Ordering::Relaxed));
        assert_eq!(levels, [3, 1, 3]);
        assert_eq!(set_level(&records, 8, 3), 0);
    }

    #[test]
    fn a_level_past_off_is_off() {
        let a = AtomicU8::new(1);
        set_level(&[ChannelRecord { hash: 1, level: &a }], 1, 200);
        assert_eq!(a.load(Ordering::Relaxed), OFF);
    }

    #[test]
    fn the_record_is_the_c_layout() {
        // The hash, then the level's address, aligned as a pointer: 8 bytes on the device, 16 on a 64-bit host.
        let ptr = core::mem::size_of::<*const u8>();
        assert_eq!(core::mem::offset_of!(ChannelRecord, level), ptr.max(4));
        assert_eq!(core::mem::size_of::<ChannelRecord>(), 2 * ptr.max(4));
    }

    #[test]
    fn a_level_line_names_a_hash_in_hex_and_a_level() {
        assert_eq!(parse_line("L 1d3fbde7 3"), Some((0x1d3f_bde7, 3)));
        assert_eq!(parse_line("L 1D3FBDE7 0\r"), Some((0x1d3f_bde7, 0)));
        assert_eq!(parse_line("L 1d3fbde7"), None);
        assert_eq!(parse_line("L zz 3"), None);
        assert_eq!(parse_line("L 1d3fbde7 6"), None);
        assert_eq!(parse_line("L 1d3fbde7 3 x"), None);
        assert_eq!(parse_line("B 0 0 1"), None);
    }

    #[test]
    fn the_rust_channel_starts_at_debug() {
        assert_eq!(RUST_LEVEL.load(Ordering::Relaxed), 1);
    }
}
