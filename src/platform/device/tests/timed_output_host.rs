//! Tests the timed output core: MIDI, CV and gate events delivered at play-timeline stamps.

use deluge_midi_wire::{Sysex7Status, Ump, message_to_ump, sysex7};
use deluge_platform_device::timed_output::core::*;

/// A CV lead of about nine frames, long enough to see the word go before its gate.
const CFG: Config = Config {
    max_ahead_frames: 640,
    cv_lead_micros: 200,
    tolerance_micros: 22,
};

/// Hardware that records what the service sent, with room and a bus the test controls.
struct Rec {
    din: Vec<u8>,
    din_room: usize,
    usb: Vec<[u8; 4]>,
    usb_room: usize,
    log: Vec<String>,
    bus_busy: bool,
}

impl Rec {
    fn new() -> Self {
        Self {
            din: Vec::new(),
            din_room: usize::MAX,
            usb: Vec::new(),
            usb_room: usize::MAX,
            log: Vec::new(),
            bus_busy: false,
        }
    }
}

impl Outputs for Rec {
    fn din_write(&mut self, bytes: &[u8]) -> usize {
        let n = bytes.len().min(self.din_room);
        self.din.extend_from_slice(&bytes[..n]);
        self.din_room -= n;
        n
    }
    fn usb_send(&mut self, p: [u8; 4]) -> bool {
        if self.usb_room == 0 {
            return false;
        }
        self.usb_room -= 1;
        self.usb.push(p);
        true
    }
    fn gate_set(&mut self, ch: u8, level: bool) {
        self.log.push(format!("gate{ch}={}", level as u8));
    }
    fn cv_write(&mut self, ch: u8, v: u16) -> bool {
        if self.bus_busy {
            return false;
        }
        self.log.push(format!("cv{ch}={v}"));
        true
    }
}

fn at(frame: u32, micros: u64) -> Clock {
    Clock { frame, micros }
}

#[test]
fn frames_until_counts_ahead_and_reads_past_now_and_stale_as_due() {
    assert_eq!(frames_until(1100, 1000, 640), 100);
    assert_eq!(frames_until(900, 1000, 640), 0);
    assert_eq!(frames_until(STAMP_NOW, 1000, 640), 0);
    assert_eq!(frames_until(2000, 1000, 640), 0, "stale");
    assert_eq!(frames_until(10, u32::MAX - 9, 640), 20, "across the wrap");
}

#[test]
fn frames_convert_to_micros_without_division() {
    assert_eq!(micros_for_frames(44_100), 1_000_000);
    assert_eq!(micros_for_frames(441), 10_000);
    assert_eq!(micros_for_frames(1), 22);
}

#[test]
fn midi_waits_for_its_stamp_then_goes_out_in_order() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(DIN, &[msg(0x90, 60, 100)], 1441));
    assert!(s.push_ump(DIN, &[clock_ump()], 1441));
    // 441 frames ahead: due in 10 ms.
    assert_eq!(s.fire(&CFG, at(1000, 0), &mut r), Some(10_000));
    assert!(r.din.is_empty());
    assert_eq!(s.fire(&CFG, at(1441, 10_000), &mut r), None);
    assert_eq!(r.din, [0x90, 60, 100, 0xF8]);
}

#[test]
fn a_message_not_yet_due_holds_back_the_ones_behind_it() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_ump(DIN, &[msg(0x90, 60, 100)], 1441);
    s.push_ump(DIN, &[clock_ump()], STAMP_NOW);
    s.fire(&CFG, at(1000, 0), &mut r);
    assert!(r.din.is_empty());
}

#[test]
fn din_short_of_room_sends_what_fits_and_retries() {
    let mut s = Service::new();
    let mut r = Rec::new();
    r.din_room = 2;
    s.push_ump(DIN, &[msg(0x90, 60, 100)], STAMP_NOW);
    assert_eq!(
        s.fire(&CFG, at(1000, 5_000), &mut r),
        Some(5_000 + RETRY_MICROS)
    );
    assert_eq!(r.din, [0x90, 60]);
    r.din_room = 16;
    assert_eq!(s.fire(&CFG, at(1005, 5_100), &mut r), None);
    assert_eq!(r.din, [0x90, 60, 100]);
}

#[test]
fn a_message_split_across_the_byte_ring_goes_out_whole() {
    let mut s = Service::new();
    let mut r = Rec::new();
    // Walk the byte ring's start to near its end, so the next message wraps.
    for _ in 0..340 {
        s.push_ump(DIN, &[msg(0x90, 60, 100)], STAMP_NOW);
        s.fire(&CFG, at(0, 0), &mut r);
    }
    r.din.clear();
    s.push_ump(DIN, &[msg(0xB0, 7, 99)], STAMP_NOW);
    s.push_ump(DIN, &[msg(0xB0, 8, 98)], STAMP_NOW);
    s.fire(&CFG, at(0, 0), &mut r);
    assert_eq!(r.din, [0xB0, 7, 99, 0xB0, 8, 98]);
}

#[test]
fn usb_sends_whole_packets_until_the_queue_refuses() {
    let mut s = Service::new();
    let mut r = Rec::new();
    r.usb_room = 1;
    assert!(s.push_ump(USB, &[msg(0x90, 60, 100)], STAMP_NOW));
    assert!(s.push_ump(USB, &[msg(0x80, 60, 0)], STAMP_NOW));
    assert_eq!(s.fire(&CFG, at(0, 0), &mut r), Some(RETRY_MICROS));
    assert_eq!(r.usb, [[0x09, 0x90, 60, 100]]);
    r.usb_room = 4;
    s.fire(&CFG, at(5, 100), &mut r);
    assert_eq!(r.usb.len(), 2);
}

#[test]
fn a_fire_sends_at_most_its_usb_share_and_comes_back_for_the_rest() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(USB, &sysex_batch(1024), STAMP_NOW)); // 1,024 bytes, three a packet
    assert_eq!(s.fire(&CFG, at(0, 0), &mut r), Some(RETRY_MICROS));
    assert_eq!(r.usb.len(), USB_PACKETS_PER_FIRE);
    let mut fires = 1;
    loop {
        fires += 1;
        if s.fire(&CFG, at(0, 0), &mut r).is_none() {
            break;
        }
    }
    assert_eq!(r.usb.len(), 342);
    assert_eq!(fires, 342usize.div_ceil(USB_PACKETS_PER_FIRE));
}

#[test]
fn a_batch_that_is_neither_one_message_nor_sysex_is_refused() {
    let mut s = Service::new();
    assert!(!s.push_ump(USB, &[note(0), note(0)], STAMP_NOW));
    assert!(!s.push_ump(DIN, &[], STAMP_NOW));
    assert_eq!(
        s.stats().dropped,
        1,
        "an empty write is not a dropped message"
    );
}

#[test]
fn cv_goes_out_its_lead_before_the_stamp_and_its_gate_at_the_stamp() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_cv(0, 1234, 1441);
    s.push_gate(0, true, 1441);
    // The first wake is for the CV, its lead before the stamp's 10 ms.
    assert_eq!(s.fire(&CFG, at(1000, 0), &mut r), Some(9_800));
    // Nine frames (204 µs) before the stamp: the CV goes, the gate waits for its stamp.
    assert_eq!(s.fire(&CFG, at(1432, 9_800), &mut r), Some(9_800 + 204));
    assert_eq!(r.log, ["cv0=1234"]);
    assert_eq!(s.fire(&CFG, at(1441, 10_004), &mut r), None);
    assert_eq!(r.log, ["cv0=1234", "gate0=1"]);
}

#[test]
fn a_gate_waits_for_its_cv_when_the_bus_is_busy() {
    let mut s = Service::new();
    let mut r = Rec::new();
    r.bus_busy = true;
    s.push_cv(1, 7, STAMP_NOW);
    s.push_gate(1, true, STAMP_NOW);
    assert_eq!(s.fire(&CFG, at(0, 0), &mut r), Some(RETRY_MICROS));
    assert!(r.log.is_empty());
    r.bus_busy = false;
    s.fire(&CFG, at(5, 100), &mut r);
    assert_eq!(r.log, ["cv1=7", "gate1=1"]);
    assert_eq!(s.stats().late, 0, "as soon as possible is never late");
}

#[test]
fn a_gate_without_a_cv_channel_never_waits() {
    let mut s = Service::new();
    let mut r = Rec::new();
    r.bus_busy = true;
    s.push_cv(0, 7, STAMP_NOW);
    s.push_gate(3, true, STAMP_NOW);
    s.fire(&CFG, at(0, 0), &mut r);
    assert_eq!(r.log, ["gate3=1"]);
}

#[test]
fn a_gate_does_not_wait_for_a_later_note_s_cv() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_gate(0, false, 1000);
    s.push_cv(0, 9, 1400);
    s.fire(&CFG, at(1000, 0), &mut r);
    assert_eq!(r.log, ["gate0=0"]);
}

#[test]
fn gate_edges_sort_by_stamp_and_equal_stamps_keep_their_order() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_gate(2, true, 1100);
    s.push_gate(2, false, 1050);
    s.push_gate(2, true, 1050);
    s.fire(&CFG, at(1100, 10_000), &mut r);
    assert_eq!(r.log, ["gate2=0", "gate2=1", "gate2=1"]);
}

#[test]
fn an_as_soon_as_possible_edge_replaces_the_channel_s_queued_edges() {
    let mut s = Service::new();
    let mut r = Rec::new();
    // A clock pulse the render queued, then Stop between renders: the off is the last word.
    s.push_gate(2, true, 1100);
    s.push_gate(3, true, 1100);
    s.push_gate(2, false, STAMP_NOW);
    s.fire(&CFG, at(1100, 0), &mut r);
    assert_eq!(r.log, ["gate2=0", "gate3=1"]);
}

#[test]
fn an_as_soon_as_possible_cv_word_replaces_the_channel_s_queued_words() {
    let mut s = Service::new();
    let mut r = Rec::new();
    // A note's voltage the render queued, then a pitch bend between renders: the bend's value
    // stands, and the note's gate still waits for no older word.
    s.push_cv(0, 100, 1441);
    s.push_gate(0, true, 1441);
    s.push_cv(0, 105, STAMP_NOW);
    s.fire(&CFG, at(1441, 10_000), &mut r);
    assert_eq!(r.log, ["cv0=105", "gate0=1"]);
}

#[test]
fn an_as_soon_as_possible_note_waits_for_its_cv_but_a_gate_switched_now_does_not() {
    let mut s = Service::new();
    let mut r = Rec::new();
    r.bus_busy = true;
    s.push_cv(0, 3, STAMP_NOW);
    s.push_gate(0, true, STAMP_NOW);
    s.push_cv(1, 4, STAMP_NOW);
    assert!(s.gate_now(1, false));
    s.fire(&CFG, at(0, 0), &mut r);
    assert_eq!(r.log, ["gate1=0"]);
}

#[test]
fn a_gate_switched_now_drops_its_queued_edges_only() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_gate(0, true, 1441);
    s.push_gate(1, true, 1441);
    s.gate_now(0, false);
    s.fire(&CFG, at(1000, 0), &mut r);
    assert_eq!(r.log, ["gate0=0"]);
    s.fire(&CFG, at(1441, 10_000), &mut r);
    assert_eq!(r.log, ["gate0=0", "gate1=1"]);
}

/// The device's timing: a CV lead of 50 µs against a tolerance of about a sample.
const DEVICE: Config = Config {
    max_ahead_frames: 640,
    cv_lead_micros: 50,
    tolerance_micros: 22,
};

#[test]
fn with_the_device_s_timing_a_note_s_cv_goes_out_before_its_gate_s_fire() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_cv(0, 7, 1441);
    s.push_gate(0, true, 1441);
    // Three frames (68 µs) before the stamp: within the lead and tolerance for the CV, not for the
    // gate.
    let next = s.fire(&DEVICE, at(1438, 0), &mut r);
    assert_eq!(r.log, ["cv0=7"]);
    assert_eq!(next, Some(68));
    s.fire(&DEVICE, at(1441, 68), &mut r);
    assert_eq!(r.log, ["cv0=7", "gate0=1"]);
}

#[test]
fn a_full_queue_refuses_and_counts_the_drop() {
    let mut s = Service::new();
    for _ in 0..16 {
        assert!(s.push_gate(0, true, 1441));
    }
    assert!(!s.push_gate(0, true, 1441));
    assert!(!s.push_cv(5, 0, 1441), "no such channel");
    assert_eq!(s.stats().dropped, 2);
}

#[test]
fn a_sysex_batch_larger_than_its_queue_is_refused_whole() {
    let mut s = Service::new();
    assert!(!s.push_ump(DIN, &sysex_batch(1100), STAMP_NOW));
    assert_eq!(s.ump_room(DIN), 1024);
}

#[test]
fn an_event_sent_more_than_a_sample_after_its_stamp_counts_as_late() {
    let mut s = Service::new();
    let mut r = Rec::new();
    s.push_gate(3, true, 1000);
    s.push_cv(0, 1, 1000);
    s.fire(&CFG, at(1010, 0), &mut r);
    assert_eq!(r.log, ["cv0=1", "gate3=1"]);
    assert_eq!(s.stats().late, 2);
    assert_eq!(s.stats().cv_late, 1);
}

#[test]
fn next_cv_write_is_the_earliest_word_less_its_lead() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert_eq!(s.next_cv_write(&CFG, at(1000, 0)), None);
    s.push_cv(1, 5, 1441);
    s.push_cv(0, 5, 1220);
    assert_eq!(
        s.next_cv_write(&CFG, at(1000, 0)),
        Some(micros_for_frames(220) - 200)
    );
    s.fire(&CFG, at(1441, 10_000), &mut r);
    assert_eq!(
        s.next_cv_write(&CFG, at(1441, 10_000)),
        None,
        "written words reserve nothing"
    );
}

// ---- UMP writes: encoded on write, held behind an open SysEx ----

fn msg(status: u8, data1: u8, data2: u8) -> Ump {
    message_to_ump(status, data1, data2, 0).unwrap()
}

fn note(group: u8) -> Ump {
    message_to_ump(0x90, 0x3C, 0x40, group).unwrap()
}

fn clock_ump() -> Ump {
    message_to_ump(0xF8, 0, 0, 0).unwrap()
}

/// One SysEx of `total` bytes (F0 and F7 included) as one batch on group 0.
fn sysex_batch(total: usize) -> std::vec::Vec<Ump> {
    let payload: std::vec::Vec<u8> = (0..total - 2).map(|i| (i & 0x7F) as u8).collect();
    let chunks: std::vec::Vec<&[u8]> = payload.chunks(6).collect();
    if chunks.len() <= 1 {
        return std::vec![sysex7(
            0,
            Sysex7Status::Complete,
            chunks.first().copied().unwrap_or(&[])
        )];
    }
    chunks
        .iter()
        .enumerate()
        .map(|(i, c)| {
            let status = match i {
                0 => Sysex7Status::Start,
                _ if i + 1 == chunks.len() => Sysex7Status::End,
                _ => Sysex7Status::Continue,
            };
            sysex7(0, status, c)
        })
        .collect()
}

/// Fills `bytes` of the DIN byte queue in a few entries.
fn fill_din(s: &mut Service, mut bytes: usize) {
    while bytes > 0 {
        let n = bytes.min(386);
        assert!(s.push_ump(DIN, &sysex_batch(n), STAMP_NOW));
        bytes -= n;
    }
}

/// Everything queued, sent now: fires until the service asks for none sooner than a retry.
fn drain(s: &mut Service, r: &mut Rec) {
    for _ in 0..64 {
        if s.fire(&CFG, at(100_000, 0), r) != Some(RETRY_MICROS) {
            return;
        }
    }
}

#[test]
fn ump_note_encodes_as_today() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(DIN, &[note(0)], STAMP_NOW));
    assert!(s.push_ump(USB, &[note(1)], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.din, [0x90, 0x3C, 0x40]);
    assert_eq!(r.usb, [[0x19, 0x90, 0x3C, 0x40]]);
}

#[test]
fn sysex_batch_is_one_entry_at_its_stamp() {
    let mut s = Service::new();
    let mut r = Rec::new();
    let batch = [
        sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6]),
        sysex7(0, Sysex7Status::Continue, &[7, 8, 9, 10, 11, 12]),
        sysex7(0, Sysex7Status::End, &[13]),
    ];
    assert!(s.push_ump(DIN, &batch, 1441));
    s.fire(&CFG, at(1000, 0), &mut r);
    assert!(r.din.is_empty());
    s.fire(&CFG, at(1441, 10_000), &mut r);
    assert_eq!(
        r.din,
        [0xF0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0xF7]
    );
}

#[test]
fn refused_batch_queues_nothing_and_leaves_encoder_closed() {
    let mut s = Service::new();
    let mut r = Rec::new();
    fill_din(&mut s, 1020);
    // 1,020 bytes queued: a Start and an End (14 bytes framed) do not fit.
    let batch = [
        sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6]),
        sysex7(0, Sysex7Status::End, &[7, 8, 9, 10, 11, 12]),
    ];
    let dropped = s.stats().dropped;
    assert!(!s.push_ump(DIN, &batch, STAMP_NOW));
    assert_eq!(
        s.stats().dropped,
        dropped,
        "a refused SysEx batch is tried again, not lost"
    );
    drain(&mut s, &mut r);
    r.din.clear();
    assert!(s.push_ump(DIN, &[note(0)], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.din, [0x90, 0x3C, 0x40]);
}

#[test]
fn exact_fit_is_queued_whole() {
    let mut s = Service::new();
    let mut r = Rec::new();
    fill_din(&mut s, 1010);
    // 1,010 bytes queued: a 14-byte SysEx fills the queue exactly.
    let batch = [
        sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6]),
        sysex7(0, Sysex7Status::End, &[7, 8, 9, 10, 11, 12]),
    ];
    assert!(s.push_ump(DIN, &batch, STAMP_NOW));
    assert_eq!(s.ump_room(DIN), 0);
    drain(&mut s, &mut r);
    assert_eq!(r.din.len(), 1024);
    assert_eq!(
        r.din[1010..],
        [0xF0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0xF7]
    );
}

#[test]
fn held_messages_follow_the_end_in_order() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(
        DIN,
        &[sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6])],
        1100
    ));
    assert!(s.push_ump(DIN, &[note(0)], 1110));
    assert!(s.push_ump(DIN, &[message_to_ump(0x80, 0x3C, 0x00, 0).unwrap()], 1120));
    assert!(s.push_ump(DIN, &[sysex7(0, Sysex7Status::End, &[7])], 1105));
    s.fire(&CFG, at(1105, 0), &mut r);
    assert_eq!(r.din, [0xF0, 1, 2, 3, 4, 5, 6, 7, 0xF7]);
    s.fire(&CFG, at(1110, 0), &mut r);
    assert_eq!(r.din[9..], [0x90, 0x3C, 0x40]);
    s.fire(&CFG, at(1120, 0), &mut r);
    assert_eq!(r.din[12..], [0x80, 0x3C, 0x00]);
}

#[test]
fn realtime_passes_an_open_sysex() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(
        DIN,
        &[sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6])],
        STAMP_NOW
    ));
    assert!(s.push_ump(DIN, &[clock_ump()], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.din, [0xF0, 1, 2, 3, 4, 5, 6, 0xF8]);
}

#[test]
fn usb_holds_only_the_open_group() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(
        USB,
        &[sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6])],
        STAMP_NOW
    ));
    assert!(s.push_ump(USB, &[note(1)], STAMP_NOW));
    assert!(s.push_ump(USB, &[note(0)], STAMP_NOW));
    drain(&mut s, &mut r);
    // The Start's first six bytes go (F0 + five), its sixth byte waits in the encoder's carry.
    assert_eq!(
        r.usb,
        [
            [0x04, 0xF0, 1, 2],
            [0x04, 3, 4, 5],
            [0x19, 0x90, 0x3C, 0x40]
        ]
    );
    assert!(s.push_ump(USB, &[sysex7(0, Sysex7Status::End, &[7])], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.usb[3..], [[0x07, 6, 7, 0xF7], [0x09, 0x90, 0x3C, 0x40]]);
}

#[test]
fn full_holding_queue_refuses() {
    let mut s = Service::new();
    assert!(s.push_ump(
        DIN,
        &[sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6])],
        STAMP_NOW
    ));
    // Note-offs, which may take the slots kept for them too.
    for _ in 0..64 {
        assert!(s.push_ump(DIN, &[note_off(0)], STAMP_NOW));
    }
    let dropped = s.stats().dropped;
    assert!(!s.push_ump(DIN, &[note_off(0)], STAMP_NOW));
    assert_eq!(s.stats().dropped, dropped + 1);
}

#[test]
fn reset_usb_encoder_drops_open_sysex_and_held() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(
        USB,
        &[sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6])],
        STAMP_NOW
    ));
    assert!(s.push_ump(USB, &[note(0)], STAMP_NOW));
    drain(&mut s, &mut r);
    r.usb.clear();
    s.reset_usb_encoder();
    assert!(s.push_ump(USB, &[sysex7(0, Sysex7Status::Complete, &[9])], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.usb, [[0x07, 0xF0, 9, 0xF7]]);
}

#[test]
fn ump_room_counts_din_bytes_and_usb_packets_times_three() {
    let mut s = Service::new();
    assert_eq!(s.ump_room(DIN), 1024);
    assert_eq!(s.ump_room(USB), 3072);
    assert_eq!(s.ump_room(2), 0);
    assert!(s.push_ump(DIN, &[note(0)], 1441));
    assert_eq!(s.ump_room(DIN), 1021);
    for _ in 0..255 {
        assert!(s.push_ump(DIN, &[clock_ump()], STAMP_NOW));
    }
    assert_eq!(s.ump_room(DIN), 0);
}

/// A MIDI 1.0 voice packet that no port can carry: its data byte has the top bit set.
fn non_conforming() -> Ump {
    Ump {
        words: [0x2090_8040, 0, 0, 0],
    }
}

fn note_off(group: u8) -> Ump {
    message_to_ump(0x80, 60, 0, group).unwrap()
}

#[test]
fn a_message_no_port_can_carry_is_refused_not_held() {
    let mut s = Service::new();
    let mut r = Rec::new();
    let open = sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6]);
    assert!(s.push_ump(DIN, &[open], STAMP_NOW));
    assert!(!s.push_ump(DIN, &[non_conforming()], STAMP_NOW));
    assert!(s.push_ump(USB, &[open], STAMP_NOW));
    assert!(!s.push_ump(USB, &[non_conforming()], STAMP_NOW));
    assert_eq!(s.stats().dropped, 2);
    assert!(s.push_ump(DIN, &[note(0)], STAMP_NOW));
    assert!(s.push_ump(DIN, &[sysex7(0, Sysex7Status::End, &[7])], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.din, [0xF0, 1, 2, 3, 4, 5, 6, 7, 0xF7, 0x90, 60, 64]);
}

#[test]
fn a_full_holding_queue_keeps_room_for_note_offs() {
    let mut s = Service::new();
    let open = sysex7(0, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6]);
    assert!(s.push_ump(DIN, &[open], STAMP_NOW));
    let mut held = 0;
    while s.push_ump(DIN, &[note(0)], STAMP_NOW) {
        held += 1;
    }
    assert!(held < 64, "note-ons stop short of the holding queue's end");
    assert!(s.push_ump(DIN, &[note_off(0)], STAMP_NOW));
    assert!(s.push_ump(USB, &[open], STAMP_NOW));
    let mut held = 0;
    while s.push_ump(USB, &[note(0)], STAMP_NOW) {
        held += 1;
    }
    assert!(held < 256, "note-ons stop short of the holding queue's end");
    assert!(s.push_ump(USB, &[note_off(0)], STAMP_NOW));
}

#[test]
fn a_detach_drops_the_packets_still_queued_for_the_gone_connection() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(USB, &[note(1)], STAMP_NOW));
    assert!(s.push_ump(USB, &sysex_batch(600), STAMP_NOW));
    s.reset_usb_encoder();
    assert!(s.push_ump(USB, &[sysex7(0, Sysex7Status::Complete, &[9])], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.usb, [[0x07, 0xF0, 9, 0xF7]]);
}

#[test]
fn after_a_detach_a_group_that_held_messages_holds_none() {
    let mut s = Service::new();
    let mut r = Rec::new();
    let open = sysex7(2, Sysex7Status::Start, &[1, 2, 3, 4, 5, 6]);
    assert!(s.push_ump(USB, &[open], STAMP_NOW));
    assert!(s.push_ump(USB, &[note(2)], STAMP_NOW));
    s.reset_usb_encoder();
    assert!(s.push_ump(USB, &[note(2)], STAMP_NOW));
    drain(&mut s, &mut r);
    assert_eq!(r.usb, [[0x29, 0x90, 60, 64]]);
}

#[test]
fn a_long_sysex_sent_over_several_fires_is_late_only_if_its_start_is() {
    let mut s = Service::new();
    let mut r = Rec::new();
    assert!(s.push_ump(USB, &sysex_batch(1024), 1000));
    let mut micros = 10_000;
    let mut frame = 1000;
    while s.fire(&CFG, at(frame, micros), &mut r).is_some() {
        micros += RETRY_MICROS;
        frame += 5;
    }
    assert_eq!(r.usb.len(), 342);
    assert_eq!(s.stats().late, 0);
}
