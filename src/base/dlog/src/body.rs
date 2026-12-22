//! A frame's body as a site builds it: its record's id (LEB128), then its arguments' bytes.

/// A frame body under construction, on the stack.
pub struct Body {
    buf: [u8; Body::CAPACITY],
    len: usize,
    overflowed: bool,
}

impl Body {
    /// The most bytes a body holds: a frame is `[len u8][site][Δt][payload]`, and the writer adds Δt (at least one
    /// byte) to the site and payload the body holds. A span's frame also carries its context byte, so a span body
    /// this full, or a frame whose Δt takes more than a byte, is refused by the writer and counted as a drop, after
    /// which the reader closes the slices it had open.
    pub const CAPACITY: usize = 254;

    /// A body naming site @p id.
    #[inline(always)]
    #[must_use]
    pub fn new(id: u64) -> Self {
        let mut body = Self {
            buf: [0; Self::CAPACITY],
            len: 0,
            overflowed: false,
        };
        let mut v = id;
        loop {
            let byte = (v & 0x7f) as u8;
            v >>= 7;
            if v == 0 {
                body.put_bytes(&[byte]);
                break;
            }
            body.put_bytes(&[byte | 0x80]);
        }
        body
    }

    /// Appends @p bytes; past the capacity the body is spoiled and `frame` gives nothing.
    #[inline(always)]
    pub fn put_bytes(&mut self, bytes: &[u8]) {
        match self.buf.get_mut(self.len..self.len + bytes.len()) {
            Some(dest) => {
                dest.copy_from_slice(bytes);
                self.len += bytes.len();
            }
            None => self.overflowed = true,
        }
    }

    /// The bytes it can still take.
    #[must_use]
    pub fn room(&self) -> usize {
        Self::CAPACITY - self.len
    }

    /// The bytes written so far.
    #[must_use]
    pub fn as_slice(&self) -> &[u8] {
        &self.buf[..self.len]
    }

    /// The whole body, or None when its arguments did not fit in one frame.
    #[must_use]
    pub fn frame(&self) -> Option<&[u8]> {
        (!self.overflowed).then(|| self.as_slice())
    }
}
