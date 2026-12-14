//! Tests the MIDI reads behind `deluge_midi_read_ump`: DIN bytes and USB-MIDI packets go through a port's
//! `deluge_midi` receiver into stamped UMP, within the read's room, and nothing taken from a source is lost.
//!
//! A scripted link over a `VecDeque` of stamped frames stands in for the UART buffer and the USB class's packet queue;
//! the computer's tests read the host's USB stand-in through `deluge_midi_read_ump` itself.

use std::cell::RefCell;
use std::collections::VecDeque;
use std::rc::Rc;
use std::sync::Mutex;

use deluge_midi::connection::{Link, Receiver};
use deluge_midi::wire::{DinDecoder, DinEncoder, Stamped, UsbDecoder, UsbEncoder};
use deluge_platform_device::peripherals::hosted_midi::{
    PERIPHERAL_PORT, deluge_midi_endpoint_accept,
};
use deluge_platform_device::peripherals::midi_read::{
    DIN_BYTES_PER_READ, ReaderState, deluge_midi_read_ump, read_din, read_usb,
};
use deluge_platform_device::peripherals::usb_midi_host::{
    deluge_host_usb_midi_attach, deluge_host_usb_midi_in, peripheral_generation,
};
use deluge_platform_device::sys::DelugeMidiUmp;

/// Frames a test queues, each with its stamp; clones share them.
#[derive(Clone)]
struct Script<F>(Rc<RefCell<VecDeque<(F, u32)>>>);

impl<F> Script<F> {
    fn new(frames: impl IntoIterator<Item = (F, u32)>) -> Self {
        Self(Rc::new(RefCell::new(frames.into_iter().collect())))
    }
    fn left(&self) -> usize {
        self.0.borrow().len()
    }
}

impl Link for Script<u8> {
    type Frame = u8;
    type Decoder = DinDecoder;
    type Encoder = DinEncoder;
    fn identity(&self) -> Option<u32> {
        Some(0)
    }
    fn decoder(&self) -> DinDecoder {
        DinDecoder::new()
    }
    fn encoder(&self) -> DinEncoder {
        DinEncoder::new()
    }
    fn try_recv(&mut self) -> Option<(u8, u32)> {
        self.0.borrow_mut().pop_front()
    }
    fn free(&self) -> usize {
        0
    }
    fn send(&mut self, _frame: u8) -> bool {
        false
    }
    async fn wait_recv(&mut self) {}
    async fn wait_free(&mut self) {}
}

impl Link for Script<[u8; 4]> {
    type Frame = [u8; 4];
    type Decoder = UsbDecoder;
    type Encoder = UsbEncoder;
    fn identity(&self) -> Option<u32> {
        Some(1)
    }
    fn decoder(&self) -> UsbDecoder {
        UsbDecoder::new()
    }
    fn encoder(&self) -> UsbEncoder {
        UsbEncoder::new()
    }
    fn try_recv(&mut self) -> Option<([u8; 4], u32)> {
        self.0.borrow_mut().pop_front()
    }
    fn free(&self) -> usize {
        0
    }
    fn send(&mut self, _frame: [u8; 4]) -> bool {
        false
    }
    async fn wait_recv(&mut self) {}
    async fn wait_free(&mut self) {}
}

fn din(rx: &mut Receiver<Script<u8>>, room: usize) -> Vec<Stamped> {
    let mut out = Vec::new();
    let n = read_din(rx, room, |s| out.push(s));
    assert_eq!(n, out.len());
    out
}

fn usb(rx: &mut Receiver<Script<[u8; 4]>>, room: usize) -> Vec<Stamped> {
    let mut out = Vec::new();
    let n = read_usb(rx, room, |s| out.push(s));
    assert_eq!(n, out.len());
    out
}

fn words(out: &[Stamped]) -> Vec<u32> {
    out.iter().map(|s| s.ump.words[0]).collect()
}

fn note_on(key: u8) -> [u8; 4] {
    [0x09, 0x90, key, 0x40]
}

#[test]
fn din_note_carries_completing_stamp() {
    let source = Script::new([(0x90, 1), (0x3C, 2), (0x40, 3)]);
    let out = din(&mut Receiver::new(source), 64);
    assert_eq!(words(&out), [0x2090_3C40]);
    assert_eq!(out[0].stamp, 3);
}

#[test]
fn din_reads_twelve_then_the_rest() {
    assert_eq!(DIN_BYTES_PER_READ, 12);
    let source = Script::new(
        (0..5u8)
            .flat_map(|k| [0x90, 0x3C + k, 0x40])
            .map(|b| (b, 0)),
    );
    let mut rx = Receiver::new(source.clone());
    let first = din(&mut rx, 64);
    assert_eq!(
        words(&first),
        [0x2090_3C40, 0x2090_3D40, 0x2090_3E40, 0x2090_3F40]
    );
    assert_eq!(source.left(), 3);
    let second = din(&mut rx, 64);
    assert_eq!(words(&second), [0x2090_4040]);
    assert_eq!(source.left(), 0);
}

#[test]
fn din_stops_when_full() {
    let source = Script::new(
        [0x90, 0x3C, 0x40, 0x90, 0x3C, 0x41]
            .into_iter()
            .map(|b| (b, 0)),
    );
    let mut rx = Receiver::new(source.clone());
    assert_eq!(words(&din(&mut rx, 1)), [0x2090_3C40]);
    // A byte is taken only while there is room for what it completes
    assert_eq!(source.left(), 3);
    assert_eq!(words(&din(&mut rx, 1)), [0x2090_3C41]);
}

#[test]
fn usb_drains_every_transfer() {
    let source = Script::new((0..40u8).map(|k| (note_on(k), u32::from(k / 16))));
    let out = usb(&mut Receiver::new(source.clone()), 64);
    assert_eq!(out.len(), 40);
    assert_eq!(source.left(), 0);
    for (k, s) in out.iter().enumerate() {
        assert_eq!(s.ump.words[0], 0x2090_0040 | ((k as u32) << 8));
        assert_eq!(s.stamp, k as u32 / 16);
    }
}

#[test]
fn usb_packet_waits_for_room() {
    let source = Script::new([(note_on(0x3C), 0), (note_on(0x3D), 0)]);
    assert!(usb(&mut Receiver::new(source.clone()), 1).is_empty());
    assert_eq!(source.left(), 2);
}

#[test]
fn usb_stops_at_room() {
    let source = Script::new((0..100u8).map(|k| (note_on(k), 0)));
    let mut rx = Receiver::new(source.clone());
    assert_eq!(usb(&mut rx, 64).len(), 63);
    assert_eq!(usb(&mut rx, 64).len(), 37);
    assert_eq!(source.left(), 0);
}

#[test]
fn reader_state_refuses_an_overlapping_reader() {
    let state = ReaderState::new(0u32);
    let inner = state.with(|n| {
        *n += 1;
        state.with(|n| *n += 1)
    });
    assert_eq!(inner, Some(None));
    assert_eq!(state.with(|n| *n), Some(1));
}

#[test]
fn reader_state_frees_after_a_panicking_reader() {
    let state = ReaderState::new(0u32);
    let unwound = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        state.with(|_| panic!("a reader that panics"));
    }));
    assert!(unwound.is_err());
    assert_eq!(state.with(|n| *n), Some(0));
}

/// The host's USB stand-in is process-wide: the tests that drive it take this first.
static SERIAL: Mutex<()> = Mutex::new(());

fn computer_in(packets: &[[u8; 4]]) {
    // SAFETY: `packets` holds `len` packets of initialised bytes.
    unsafe { deluge_host_usb_midi_in(packets.as_ptr().cast(), packets.len() as u32) };
}

fn read_computer() -> Vec<u32> {
    let mut dst = [DelugeMidiUmp {
        words: [0; 4],
        stamp: 0,
    }; 16];
    // SAFETY: `dst` holds `len` writable entries.
    let n = unsafe { deluge_midi_read_ump(PERIPHERAL_PORT, dst.as_mut_ptr(), dst.len() as u32) };
    dst[..n as usize].iter().map(|u| u.words[0]).collect()
}

#[test]
fn a_computer_is_not_read_until_accepted() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    deluge_host_usb_midi_attach(true);
    computer_in(&[note_on(0x3C)]);
    assert_eq!(read_computer(), Vec::<u32>::new());
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, peripheral_generation());
    assert_eq!(read_computer(), [0x2090_3C40]);
    deluge_host_usb_midi_attach(false);
}

#[test]
fn a_new_computer_connection_starts_clean() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    deluge_host_usb_midi_attach(true);
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, peripheral_generation());
    // A SysEx start the old connection never ends
    computer_in(&[[0x04, 0xF0, 0x7E, 0x01]]);
    assert_eq!(read_computer(), Vec::<u32>::new());
    deluge_host_usb_midi_attach(false);
    deluge_host_usb_midi_attach(true);
    deluge_midi_endpoint_accept(PERIPHERAL_PORT, peripheral_generation());
    // A stray SysEx end on the new connection ends nothing: none of the old connection's bytes come back with it
    computer_in(&[[0x06, 0x03, 0xF7, 0x00], note_on(0x3C)]);
    assert_eq!(read_computer(), [0x2090_3C40]);
    deluge_host_usb_midi_attach(false);
}
