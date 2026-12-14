//! Safe wrappers over the frozen legacy MIDI oracle (`oracle/legacy.h`), the differential's reference for
//! deluge-sdk's MIDI wire codecs (`deluge_midi::wire`). A migration gate: retired once MIDI library phase 3 has shipped in a release.

use core::ffi::c_void;

/// The listed fixes, as `oracle/legacy.h` numbers them, with the names a failure reports.
pub const FIXES: [(u32, &str); 11] = [
    (0, "fix 5: a corrupt USB packet drops itself alone"),
    (1, "decision 9: F4, F5, F9 and FD are dropped"),
    (
        2,
        "decision 9: code index 0x2/0x3 need their matching status",
    ),
    (
        3,
        "fix 10: F0 and F7 cancel running status and a half-received message",
    ),
    (
        4,
        "fix 11: a USB tune request is delivered and aborts a SysEx",
    ),
    (5, "fix 12: unused data bytes are 0"),
    (
        6,
        "fix 13: a USB SysEx holding a byte of 0x80 or above is dropped",
    ),
    (
        7,
        "fix 13: a USB SysEx ending in anything but F7 is dropped",
    ),
    (
        8,
        "fix 13: F0 in a code index 0x6/0x7 packet starts a new SysEx",
    ),
    (9, "fix 13: code index 0xF carries only F6 and real-time"),
    (
        10,
        "fix 13: unused USB bytes are never checked for the high bit",
    ),
];

/// Every fix on.
pub const ALL_FIXES: u32 = (1 << FIXES.len()) - 1;

#[repr(C)]
struct LegacyEvent {
    is_sysex: u8,
    cable: u8,
    status: u8,
    data1: u8,
    data2: u8,
    stamp: u32,
    sysex: *const u8,
    sysex_len: u32,
}

type LegacyCallback = unsafe extern "C" fn(*const LegacyEvent, *mut c_void);

unsafe extern "C" {
    fn legacy_reset(fixes: u32);
    fn legacy_fix_count(fix: u32) -> u32;
    fn legacy_din_push(byte: u8, stamp: u32, callback: LegacyCallback, context: *mut c_void);
    fn legacy_usb_transfer(
        packets: *const u8,
        len: u32,
        stamp: u32,
        callback: LegacyCallback,
        context: *mut c_void,
    );
    fn legacy_din_send(status: u8, data1: u8, data2: u8, out: *mut u8) -> u32;
    fn legacy_sysex_usb_pack(message: *const u8, len: u32, cable: u8, out: *mut u32) -> u32;
    fn legacy_pack_event(status: u8, data1: u8, data2: u8, cable: u8) -> u32;
}

/// What a receive path delivered: a message, or a whole SysEx with its `F0` and `F7`.
#[derive(Clone, PartialEq, Eq, Debug)]
pub enum Event {
    Message {
        cable: u8,
        status: u8,
        data1: u8,
        data2: u8,
        stamp: u32,
    },
    Sysex {
        cable: u8,
        bytes: Vec<u8>,
        stamp: u32,
    },
}

unsafe extern "C" fn collect(event: *const LegacyEvent, context: *mut c_void) {
    // SAFETY: the oracle passes a valid event, and `context` is the `Vec<Event>` `Oracle` handed it.
    let (event, events) = unsafe { (&*event, &mut *context.cast::<Vec<Event>>()) };
    events.push(if event.is_sysex != 0 {
        // SAFETY: the oracle's buffer holds `sysex_len` bytes during the callback.
        let bytes =
            unsafe { core::slice::from_raw_parts(event.sysex, event.sysex_len as usize) }.to_vec();
        Event::Sysex {
            cable: event.cable,
            bytes,
            stamp: event.stamp,
        }
    } else {
        Event::Message {
            cable: event.cable,
            status: event.status,
            data1: event.data1,
            data2: event.data2,
            stamp: event.stamp,
        }
    });
}

/// The oracle. Its state is global, so one `Oracle` lives at a time: the lock serialises the tests that use it.
pub struct Oracle {
    _lock: std::sync::MutexGuard<'static, ()>,
}

static ORACLE: std::sync::Mutex<()> = std::sync::Mutex::new(());

impl Oracle {
    /// The oracle with every receive state cleared and the fixes in `fixes` (bit n: `FIXES[n]`) on.
    pub fn new(fixes: u32) -> Self {
        let lock = ORACLE
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        // SAFETY: plain call; the lock keeps other users out.
        unsafe { legacy_reset(fixes) };
        Self { _lock: lock }
    }

    /// How often `fix` changed the legacy outcome.
    pub fn fix_count(&self, fix: u32) -> u32 {
        // SAFETY: plain call.
        unsafe { legacy_fix_count(fix) }
    }

    /// DIN bytes, byte *i* stamped `stamps[i]`.
    pub fn din(&mut self, bytes: &[u8], stamps: &[u32]) -> Vec<Event> {
        let mut events = Vec::new();
        for (&byte, &stamp) in bytes.iter().zip(stamps) {
            // SAFETY: `events` outlives the call, and `collect` takes it as a `Vec<Event>`.
            unsafe { legacy_din_push(byte, stamp, collect, (&raw mut events).cast()) };
        }
        events
    }

    /// One USB transfer of whole event packets, stamped `stamp`.
    pub fn usb_transfer(&mut self, packets: &[[u8; 4]], stamp: u32) -> Vec<Event> {
        let bytes: Vec<u8> = packets.iter().flatten().copied().collect();
        let mut events = Vec::new();
        // SAFETY: `bytes` holds `len` bytes and `events` outlives the call.
        unsafe {
            legacy_usb_transfer(
                bytes.as_ptr(),
                bytes.len() as u32,
                stamp,
                collect,
                (&raw mut events).cast(),
            )
        };
        events
    }
}

/// The DIN bytes `sendSerialMidi` writes for a message.
pub fn din_send(status: u8, data1: u8, data2: u8) -> Vec<u8> {
    let mut out = [0u8; 3];
    // SAFETY: `out` holds the 3 bytes a message can take.
    let len = unsafe { legacy_din_send(status, data1, data2, out.as_mut_ptr()) };
    out[..len as usize].to_vec()
}

/// The event packets `MIDICableUSB::sendSysex`'s packing loop gives a SysEx (`F0`…`F7`), as big-endian words.
pub fn sysex_usb_pack(message: &[u8], cable: u8) -> Vec<u32> {
    let mut out = vec![0u32; message.len() / 3 + 2];
    // SAFETY: `out` holds a packet per 3 bytes, and one more.
    let len = unsafe {
        legacy_sysex_usb_pack(
            message.as_ptr(),
            message.len() as u32,
            cable,
            out.as_mut_ptr(),
        )
    };
    out.truncate(len as usize);
    out
}

/// `deluge::midi::pack_event`'s packet for a message, as a big-endian word.
pub fn pack_event(status: u8, data1: u8, data2: u8, cable: u8) -> u32 {
    // SAFETY: plain call.
    unsafe { legacy_pack_event(status, data1, data2, cable) }
}
