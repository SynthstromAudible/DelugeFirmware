//! The event stream's frames, `[len u8][site LEB128][Δt LEB128][payload]`, and the writer that keeps the stream's
//! time and drop count. Pure, so it is tested on the host; `trace::device` owns the ring and the interrupt mask.

/// The reserved sites: frames no call-site record describes. Records start at 16 (`linker/sites.x`).
pub mod site {
    pub const HEARTBEAT: u8 = 0;
    pub const DROP: u8 = 1;
    pub const RUST_LOG: u8 = 2;
    pub const PANIC: u8 = 3;
    pub const TEXT: u8 = 4;
}

/// The largest frame, its length byte included.
pub const MAX_FRAME: usize = 256;
/// The most text one text frame carries.
pub const TEXT_CHUNK: usize = 200;
/// The most message one rust-log or panic frame carries.
pub const MESSAGE_MAX: usize = 200;
/// The heartbeat payload's version.
const HEARTBEAT_VERSION: u8 = 1;

fn put_leb(out: &mut [u8; MAX_FRAME], mut at: usize, mut v: u64) -> Option<usize> {
    loop {
        let byte = (v & 0x7f) as u8;
        v >>= 7;
        *out.get_mut(at)? = if v == 0 { byte } else { byte | 0x80 };
        at += 1;
        if v == 0 {
            return Some(at);
        }
    }
}

/// The frame of @p body (`[site LEB128][payload]`, as `deluge_trace_emit` gets it) at time delta @p delta, written
/// into @p out; its length, or None when @p body is malformed or the frame would pass MAX_FRAME.
pub fn frame(body: &[u8], delta: u64, out: &mut [u8; MAX_FRAME]) -> Option<usize> {
    let site_len = body.iter().take(10).position(|b| b & 0x80 == 0)? + 1;
    out.get_mut(1..1 + site_len)?
        .copy_from_slice(&body[..site_len]);
    let at = put_leb(out, 1 + site_len, delta)?;
    let rest = &body[site_len..];
    let end = at.checked_add(rest.len()).filter(|&e| e <= MAX_FRAME)?;
    out[at..end].copy_from_slice(rest);
    out[0] = u8::try_from(end - 1).ok()?;
    Some(end)
}

/// The cycle counter widened to 64 bits. Right while it is read at least once per wrap (10.8 s at 396.8 MHz), which
/// the 4 s heartbeat ensures: in an app image it runs on the stream executor, above thread mode, so no thread-mode
/// wait delays it; a bench image runs it in thread mode, which only benches and parks.
pub struct Clock {
    last: u32,
    high: u64,
}

impl Clock {
    pub const fn new() -> Self {
        Self { last: 0, high: 0 }
    }

    /// The 64-bit tick count at counter value @p now.
    pub fn extend(&mut self, now: u32) -> u64 {
        if now < self.last {
            self.high += 1 << 32;
        }
        self.last = now;
        self.high | u64::from(now)
    }
}

/// The stream's state: its clock, the time of the last frame written, and the frames dropped.
pub struct Writer {
    clock: Clock,
    written_at: u64,
    pending_drops: u32,
    /// A text frame is among the pending drops: the reader's line in progress lost a piece.
    pending_text: bool,
    total_drops: u32,
    ready: bool,
}

impl Writer {
    pub const fn new() -> Self {
        Self {
            clock: Clock::new(),
            written_at: 0,
            pending_drops: 0,
            pending_text: false,
            total_drops: 0,
            ready: false,
        }
    }

    /// From now on frames are written; until then each is dropped and counted.
    pub fn set_ready(&mut self) {
        self.ready = true;
    }

    /// The 64-bit tick count at counter value @p cycles.
    pub fn now(&mut self, cycles: u32) -> u64 {
        self.clock.extend(cycles)
    }

    /// Frames dropped since boot.
    pub fn total_drops(&self) -> u32 {
        self.total_drops
    }

    /// Writes @p body's frame through @p sink, which takes a whole frame or none and says which. Frames dropped
    /// before it are reported first, in a drop frame: `[count u32][text u8]`, text 1 when a text frame was among them.
    /// A frame that is not taken is counted. Δt runs from the last frame written, so the reader's time stays right
    /// across drops.
    pub fn emit(&mut self, cycles: u32, body: &[u8], sink: &mut dyn FnMut(&[u8]) -> bool) {
        let now = self.clock.extend(cycles);
        if !self.ready {
            self.drop_one(body);
            return;
        }
        let mut buf = [0u8; MAX_FRAME];
        if self.pending_drops > 0 {
            let mut drop_body = [0u8; 6];
            drop_body[0] = site::DROP;
            drop_body[1..5].copy_from_slice(&self.pending_drops.to_le_bytes());
            drop_body[5] = u8::from(self.pending_text);
            match frame(&drop_body, now - self.written_at, &mut buf) {
                Some(n) if sink(&buf[..n]) => {
                    self.written_at = now;
                    self.pending_drops = 0;
                    self.pending_text = false;
                }
                _ => {
                    self.drop_one(body);
                    return;
                }
            }
        }
        match frame(body, now - self.written_at, &mut buf) {
            Some(n) if sink(&buf[..n]) => self.written_at = now,
            _ => self.drop_one(body),
        }
    }

    /// Counts @p body's frame as dropped.
    fn drop_one(&mut self, body: &[u8]) {
        self.pending_text |= body.first() == Some(&site::TEXT);
        self.pending_drops = self.pending_drops.saturating_add(1);
        self.total_drops = self.total_drops.saturating_add(1);
    }
}

/// The heartbeat's body: `[HEARTBEAT][version][id len][id][tick_hz u32][ticks u64][drops u32]`; its length.
pub fn heartbeat_body(
    out: &mut [u8; 64],
    build_id: &[u8],
    tick_hz: u32,
    ticks: u64,
    drops: u32,
) -> usize {
    let id = &build_id[..build_id.len().min(32)];
    out[0] = site::HEARTBEAT;
    out[1] = HEARTBEAT_VERSION;
    out[2] = id.len() as u8;
    let mut at = 3 + id.len();
    out[3..at].copy_from_slice(id);
    for bytes in [
        &tick_hz.to_le_bytes()[..],
        &ticks.to_le_bytes()[..],
        &drops.to_le_bytes()[..],
    ] {
        out[at..at + bytes.len()].copy_from_slice(bytes);
        at += bytes.len();
    }
    at
}

/// A text frame's body, `[TEXT][len][≤ TEXT_CHUNK bytes]`, for @p chunk (cut to TEXT_CHUNK); its length.
pub fn text_body(out: &mut [u8; 2 + TEXT_CHUNK], chunk: &[u8]) -> usize {
    let chunk = &chunk[..chunk.len().min(TEXT_CHUNK)];
    out[0] = site::TEXT;
    out[1] = chunk.len() as u8;
    out[2..2 + chunk.len()].copy_from_slice(chunk);
    2 + chunk.len()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn collect(w: &mut Writer, cycles: u32, body: &[u8], take: bool) -> Vec<Vec<u8>> {
        let mut seen = Vec::new();
        w.emit(cycles, body, &mut |f| {
            seen.push(f.to_vec());
            take
        });
        seen
    }

    #[test]
    fn a_frame_puts_the_delta_after_the_site() {
        let mut out = [0u8; MAX_FRAME];
        let n = frame(&[0x90, 0x01, 7], 300, &mut out).unwrap();
        assert_eq!(&out[..n], &[5, 0x90, 0x01, 0xac, 0x02, 7]);
    }

    #[test]
    fn a_frame_past_the_cap_is_refused() {
        let mut out = [0u8; MAX_FRAME];
        assert!(frame(&[4; 255], 0, &mut out).is_none());
        assert!(frame(&[0x80; 11], 0, &mut out).is_none());
    }

    #[test]
    fn the_clock_carries_across_the_wrap() {
        let mut c = Clock::new();
        assert_eq!(c.extend(0xffff_fff0), 0xffff_fff0);
        assert_eq!(c.extend(0x10), (1 << 32) | 0x10);
    }

    #[test]
    fn frames_before_ready_are_dropped_and_reported_after() {
        let mut w = Writer::new();
        assert!(collect(&mut w, 10, &[20, 1], true).is_empty());
        w.set_ready();
        let seen = collect(&mut w, 110, &[20, 2], true);
        assert_eq!(
            seen,
            vec![vec![7, site::DROP, 110, 1, 0, 0, 0, 0], vec![3, 20, 0, 2]]
        );
        assert_eq!(w.total_drops(), 1);
    }

    #[test]
    fn a_drop_frame_says_whether_text_was_among_the_dropped() {
        let mut w = Writer::new();
        w.set_ready();
        collect(&mut w, 1, &[site::TEXT, 1, b'x'], false);
        collect(&mut w, 2, &[20, 1], false);
        let frames = collect(&mut w, 3, &[20, 2], true);
        assert_eq!(frames[0], vec![7, site::DROP, 3, 2, 0, 0, 0, 1]);
        // Reported, so the next drop starts clear.
        collect(&mut w, 4, &[20, 3], false);
        let frames = collect(&mut w, 5, &[20, 4], true);
        assert_eq!(frames[0], vec![7, site::DROP, 2, 1, 0, 0, 0, 0]);
    }

    #[test]
    fn a_refused_frame_is_counted_and_time_runs_from_the_last_written() {
        let mut w = Writer::new();
        w.set_ready();
        assert_eq!(collect(&mut w, 100, &[20], true), vec![vec![2, 20, 100]]);
        collect(&mut w, 150, &[20], false);
        let seen = collect(&mut w, 170, &[20], true);
        assert_eq!(
            seen,
            vec![vec![7, site::DROP, 70, 1, 0, 0, 0, 0], vec![2, 20, 0]]
        );
    }

    #[test]
    fn the_heartbeat_body_holds_id_rate_ticks_and_drops() {
        let mut out = [0u8; 64];
        let n = heartbeat_body(&mut out, &[0xab, 0xcd], 1000, 1 << 33, 7);
        assert_eq!(
            &out[..n],
            &[
                0, 1, 2, 0xab, 0xcd, 0xe8, 3, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 7, 0, 0, 0
            ]
        );
    }

    #[test]
    fn text_bodies_carry_at_most_a_chunk() {
        let mut out = [0u8; 2 + TEXT_CHUNK];
        let n = text_body(&mut out, b"hi\n");
        assert_eq!(&out[..n], &[site::TEXT, 3, b'h', b'i', b'\n']);
        assert_eq!(text_body(&mut out, &[b'x'; 300]), 2 + TEXT_CHUNK);
    }
}
