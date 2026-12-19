//! A `core::fmt::Write` into a fixed buffer, for messages the device formats itself (Rust `log` calls, panics).

use core::fmt;

/// Keeps what fits, cut on a character boundary; a cut message ends in `…`.
pub struct Truncating<'a> {
    buf: &'a mut [u8],
    len: usize,
    cut: bool,
}

impl<'a> Truncating<'a> {
    pub fn new(buf: &'a mut [u8]) -> Self {
        Self {
            buf,
            len: 0,
            cut: false,
        }
    }

    /// The bytes written, `…` replacing the tail when the message was cut.
    pub fn finish(self) -> usize {
        const ELLIPSIS: &[u8] = "…".as_bytes();
        if !self.cut || self.buf.len() < ELLIPSIS.len() {
            return self.len;
        }
        let mut end = self.len.min(self.buf.len() - ELLIPSIS.len());
        while end > 0 && end < self.len && self.buf[end] & 0xc0 == 0x80 {
            end -= 1;
        }
        self.buf[end..end + ELLIPSIS.len()].copy_from_slice(ELLIPSIS);
        end + ELLIPSIS.len()
    }
}

impl fmt::Write for Truncating<'_> {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        if self.cut {
            return Ok(());
        }
        let room = self.buf.len() - self.len;
        let take = if s.len() <= room {
            s.len()
        } else {
            self.cut = true;
            let mut n = room;
            while !s.is_char_boundary(n) {
                n -= 1;
            }
            n
        };
        self.buf[self.len..self.len + take].copy_from_slice(&s.as_bytes()[..take]);
        self.len += take;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::fmt::Write;

    fn written(cap: usize, text: &str) -> String {
        let mut buf = vec![0u8; cap];
        let mut t = Truncating::new(&mut buf);
        let _ = write!(t, "{text}");
        let n = t.finish();
        String::from_utf8(buf[..n].to_vec()).unwrap()
    }

    #[test]
    fn a_message_that_fits_is_kept_whole() {
        assert_eq!(written(16, "hello"), "hello");
    }

    #[test]
    fn a_cut_message_ends_in_an_ellipsis() {
        assert_eq!(written(10, "0123456789abc"), "0123456…");
    }

    #[test]
    fn a_cut_never_splits_a_character() {
        assert_eq!(written(8, "abcdé€xyz"), "abcd…");
    }
}
