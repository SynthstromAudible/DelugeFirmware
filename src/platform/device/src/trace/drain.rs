//! The MIDI debug cable's read of the event ring: whole frames from the read offset to the write offset, so a reader
//! that sends them on never splits one. The ring's writer writes a frame whole or not at all, so the read offset
//! always sits at a frame's start while this is the only reader. It runs with interrupts masked, so it wraps offsets
//! by compare and subtract: the A9 has no integer divider.

/// Copies the whole frames between @p read and @p write in @p ring that fit in @p out; the bytes copied and the new
/// read offset. A length that runs past @p write ends the drain there.
pub fn take(ring: &[u8], write: usize, mut read: usize, out: &mut [u8]) -> (usize, usize) {
    let size = ring.len();
    let used = |read: usize| {
        if write >= read {
            write - read
        } else {
            write + size - read
        }
    };
    let mut n = 0;
    while used(read) > 0 {
        let whole = 1 + ring[read] as usize;
        if whole > used(read) || n + whole > out.len() {
            break;
        }
        // At most two runs: to the ring's end, then from its start.
        let first = whole.min(size - read);
        out[n..n + first].copy_from_slice(&ring[read..read + first]);
        out[n + first..n + whole].copy_from_slice(&ring[..whole - first]);
        n += whole;
        read += whole;
        if read >= size {
            read -= size;
        }
    }
    (n, read)
}

#[cfg(test)]
mod tests {
    use super::take;

    fn ring_with(frames: &[&[u8]], size: usize, start: usize) -> (Vec<u8>, usize) {
        let mut ring = vec![0u8; size];
        let mut at = start;
        for f in frames {
            for &b in [&[f.len() as u8][..], f].concat().iter() {
                ring[at] = b;
                at = (at + 1) % size;
            }
        }
        (ring, at)
    }

    #[test]
    fn whole_frames_come_out_in_order() {
        let (ring, write) = ring_with(&[b"ab", b"cde"], 32, 0);
        let mut out = [0u8; 32];
        assert_eq!(take(&ring, write, 0, &mut out), (7, 7));
        assert_eq!(&out[..7], b"\x02ab\x03cde");
    }

    #[test]
    fn a_frame_across_the_wrap_comes_out_whole() {
        let (ring, write) = ring_with(&[b"abcdef"], 8, 5);
        let mut out = [0u8; 16];
        assert_eq!(take(&ring, write, 5, &mut out), (7, write));
        assert_eq!(&out[..7], b"\x06abcdef");
    }

    #[test]
    fn a_frame_that_does_not_fit_out_stays_in_the_ring() {
        let (ring, write) = ring_with(&[b"ab", b"cdefgh"], 32, 0);
        let mut out = [0u8; 5];
        assert_eq!(take(&ring, write, 0, &mut out), (3, 3));
    }

    #[test]
    fn an_empty_ring_gives_nothing() {
        let ring = [0u8; 8];
        assert_eq!(take(&ring, 4, 4, &mut [0u8; 8]), (0, 4));
    }

    #[test]
    fn a_length_past_the_written_bytes_stops_the_drain() {
        let mut ring = [0u8; 16];
        ring[0] = 9; // claims 9 bytes; only 3 written
        assert_eq!(take(&ring, 3, 0, &mut [0u8; 16]), (0, 0));
    }
}
