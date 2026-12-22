//! Argument types: each has its events type code (DELUGE_EVENTS_U8 … DELUGE_EVENTS_STR) and its little-endian bytes.

use crate::Body;

/// A type a site may take as an argument.
pub trait Arg {
    /// Its type code in the site's record.
    const CODE: u8;
    /// Appends its bytes to @p out.
    fn put(&self, out: &mut Body);
}

macro_rules! le_args {
    ($($t:ty => $code:literal),* $(,)?) => {$(
        impl Arg for $t {
            const CODE: u8 = $code;
            #[inline(always)]
            fn put(&self, out: &mut Body) {
                out.put_bytes(&self.to_le_bytes());
            }
        }
    )*};
}

le_args!(
    u8 => 1, u16 => 2, u32 => 3, u64 => 4,
    i8 => 5, i16 => 6, i32 => 7, i64 => 8,
    f32 => 10, f64 => 11,
);

#[cfg(target_pointer_width = "32")]
le_args!(usize => 3, isize => 7);
#[cfg(target_pointer_width = "64")]
le_args!(usize => 4, isize => 8);

impl Arg for bool {
    const CODE: u8 = 9;
    #[inline(always)]
    fn put(&self, out: &mut Body) {
        out.put_bytes(&[u8::from(*self)]);
    }
}

/// A string: its length (one byte), then its bytes, cut to 255 and to the room the body has left.
impl Arg for str {
    const CODE: u8 = 12;
    fn put(&self, out: &mut Body) {
        let room = out.room().saturating_sub(1);
        let bytes = &self.as_bytes()[..self.len().min(255).min(room)];
        out.put_bytes(&[bytes.len() as u8]);
        out.put_bytes(bytes);
    }
}

impl<T: Arg + ?Sized> Arg for &T {
    const CODE: u8 = T::CODE;
    #[inline(always)]
    fn put(&self, out: &mut Body) {
        (**self).put(out);
    }
}
