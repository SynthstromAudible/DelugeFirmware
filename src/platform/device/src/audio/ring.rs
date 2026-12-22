//! Frame addressing on the SSI rings, which the SDK lends as `u32` words (2 per stereo frame) and
//! whose positions it reports in words (`deluge_bsp::audio::with_tx` / `with_rx`).

/// The frame a ring position is at, masked to the ring (`mask` = frames - 1). `None`, a ring that
/// isn't there yet, is frame 0.
#[inline]
pub(crate) fn frame_at(position_words: Option<usize>, mask: usize) -> usize {
    (position_words.unwrap_or(0) / 2) & mask
}

/// Write one stereo frame at `frame` of the ring at `ring` (left word, then right). A null `ring`
/// drops it.
///
/// # Safety
/// A non-null `ring` holds at least `2 * (frame + 1)` words, on the uncached alias.
#[inline]
pub(crate) unsafe fn write_frame(ring: *mut u32, frame: usize, l: i32, r: i32) {
    if ring.is_null() {
        return;
    }
    // SAFETY: the caller's bound on `frame`.
    unsafe {
        let p = ring.add(frame * 2);
        p.write_volatile(l as u32);
        p.add(1).write_volatile(r as u32);
    }
}

/// Read the stereo frame at `frame` of the ring at `ring`. A null `ring` reads silence.
///
/// # Safety
/// As [`write_frame`].
#[inline]
pub(crate) unsafe fn read_frame(ring: *const u32, frame: usize) -> (i32, i32) {
    if ring.is_null() {
        return (0, 0);
    }
    // SAFETY: the caller's bound on `frame`.
    unsafe {
        let p = ring.add(frame * 2);
        (p.read_volatile() as i32, p.add(1).read_volatile() as i32)
    }
}

/// A halt's fade-out, in frames: ~5.8 ms at 44.1 kHz, short enough to finish before the DMA reaches its end and long
/// enough not to click. A power of two, so the gain is a shift.
const FADE_SHIFT: u32 = 8;
pub(crate) const FADE_FRAMES: usize = 1 << FADE_SHIFT;

/// Fade the ring at `ring` (`frames` stereo frames, a power of two) to silence from frame `start`: frame `start + k`
/// is scaled by `(FADE_FRAMES - k) / FADE_FRAMES` for `k < FADE_FRAMES`, and every other frame is zeroed. Played on
/// from `start`, the ring falls to silence; the DMA loops it, so the ramp plays again each lap until
/// [`clear_ramp`] zeroes it. Written in play order from `start`, so the DMA, which moves on while this runs, meets
/// frames already faded.
///
/// # Safety
/// A non-null `ring` holds `2 * frames` words, on the uncached alias.
pub(crate) unsafe fn fade_ring(ring: *mut u32, frames: usize, start: usize) {
    debug_assert!(frames.is_power_of_two());
    let mask = frames - 1;
    for k in 0..frames {
        let frame = (start + k) & mask;
        let gain = FADE_FRAMES.saturating_sub(k) as i64;
        // SAFETY: `frame` is below `frames`; the caller's bound.
        let (l, r) = unsafe { read_frame(ring, frame) };
        let scale = |s: i32| ((i64::from(s) * gain) >> FADE_SHIFT) as i32;
        // SAFETY: as above.
        unsafe { write_frame(ring, frame, scale(l), scale(r)) };
    }
}

/// Whether the play head at frame `play` has played the whole ramp [`fade_ring`] wrote from `start`, in a ring of
/// `mask + 1` frames. Polled often enough that the head cannot lap the ring between two reads.
pub(crate) fn ramp_played(start: usize, play: usize, mask: usize) -> bool {
    (play.wrapping_sub(start) & mask) >= FADE_FRAMES
}

/// Zero the ramp [`fade_ring`] wrote from `start`, leaving the whole ring silent.
///
/// # Safety
/// As [`fade_ring`].
pub(crate) unsafe fn clear_ramp(ring: *mut u32, frames: usize, start: usize) {
    let mask = frames - 1;
    for k in 0..FADE_FRAMES {
        // SAFETY: the frame is below `frames`; the caller's bound.
        unsafe { write_frame(ring, (start + k) & mask, 0, 0) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Before board audio init there is no ring and no position: the play and record heads read as
    /// frame 0, as the MIDI capture stamps expect, rather than panicking.
    #[test]
    fn tx_play_frame_is_zero_before_audio_init() {
        assert_eq!(frame_at(None, 1023), 0);
        assert_eq!(frame_at(None, 2047), 0);
    }

    #[test]
    fn a_word_position_becomes_a_masked_frame() {
        assert_eq!(frame_at(Some(201), 1023), 100);
        assert_eq!(frame_at(Some(2 * 1024 + 6), 1023), 3);
    }

    /// A frame lands at its own two words, left then right, not at the start of the ring.
    #[test]
    fn flush_writes_at_the_play_head() {
        let mut ring = [0u32; 2048];
        unsafe { write_frame(ring.as_mut_ptr(), 100, -1, 7) };
        assert_eq!((ring[200], ring[201]), (u32::MAX, 7));
        assert!(ring[..200].iter().chain(&ring[202..]).all(|&w| w == 0));
        assert_eq!(unsafe { read_frame(ring.as_ptr(), 100) }, (-1, 7));
    }

    /// A halt's fade: the frame at the play head keeps its level, the ramp halves it halfway down, and every frame from
    /// the ramp's end round to the head is silence.
    #[test]
    fn fade_ramps_from_the_play_head_and_silences_the_rest() {
        let frames = 1024;
        let mut ring = vec![0x4000_0000u32; frames * 2];
        unsafe { fade_ring(ring.as_mut_ptr(), frames, 1000) };
        let at = |f: usize| ring[(f % frames) * 2] as i32;
        assert_eq!(at(1000), 0x4000_0000);
        assert_eq!(at(1000 + FADE_FRAMES / 2), 0x2000_0000);
        assert_eq!(at(1000 + FADE_FRAMES), 0);
        assert_eq!(at(999), 0);
        assert_eq!(
            ring[(1000 % frames) * 2 + 1] as i32,
            0x4000_0000,
            "the right channel ramps too"
        );
    }

    /// The ramp counts as played once the head is a ramp's length past its start, and not while the head is still in
    /// it or has not reached it, across the ring's wrap too.
    #[test]
    fn the_ramp_is_played_once_the_head_has_passed_it() {
        let mask = 1023;
        assert!(!ramp_played(1000, 1000, mask));
        assert!(!ramp_played(1000, (1000 + FADE_FRAMES - 1) & mask, mask));
        assert!(ramp_played(1000, (1000 + FADE_FRAMES) & mask, mask));
        assert!(ramp_played(1000, 999, mask));
    }

    /// Cleared after it has played, the ramp leaves nothing for the looping DMA to replay.
    #[test]
    fn a_cleared_fade_leaves_the_ring_silent() {
        let frames = 1024;
        let mut ring = vec![0x4000_0000u32; frames * 2];
        unsafe {
            fade_ring(ring.as_mut_ptr(), frames, 1000);
            clear_ramp(ring.as_mut_ptr(), frames, 1000);
        }
        assert!(ring.iter().all(|&w| w == 0));
    }

    /// Before init the cached ring pointers are null: writes are dropped and reads are silence.
    #[test]
    fn a_null_ring_is_silence() {
        unsafe { write_frame(core::ptr::null_mut(), 5, 1, 2) };
        assert_eq!(unsafe { read_frame(core::ptr::null(), 5) }, (0, 0));
    }
}
