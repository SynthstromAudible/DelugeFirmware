//! The argument bytes of one frame: each argument at its type's exact width, little-endian; `bool` one byte;
//! a string a `u8` length and that many bytes.

use std::borrow::Cow;

/// An argument's type, by its signature code.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum ArgType {
    U8 = 1,
    U16,
    U32,
    U64,
    I8,
    I16,
    I32,
    I64,
    Bool,
    F32,
    F64,
    Str,
}

impl ArgType {
    /// The type a signature code names, if any.
    pub fn from_code(code: u8) -> Option<Self> {
        use ArgType::*;
        [U8, U16, U32, U64, I8, I16, I32, I64, Bool, F32, F64, Str]
            .get(usize::from(code).checked_sub(1)?)
            .copied()
    }
}

/// One decoded argument.
#[derive(Clone, Debug, PartialEq)]
pub enum Value<'a> {
    U(u64),
    I(i64),
    F(f64),
    Bool(bool),
    Str(Cow<'a, str>),
}

/// Decode every argument @p types names from @p bytes; `None` when the bytes are short, long, or a code is unknown.
pub fn decode_args<'a>(types: &[u8], mut bytes: &'a [u8]) -> Option<Vec<Value<'a>>> {
    let mut out = Vec::with_capacity(types.len());
    for &code in types {
        let mut take = |n: usize| -> Option<&'a [u8]> {
            let (head, rest) = bytes.split_at_checked(n)?;
            bytes = rest;
            Some(head)
        };
        let value = match ArgType::from_code(code)? {
            ArgType::U8 => Value::U(u64::from(take(1)?[0])),
            ArgType::U16 => Value::U(u64::from(u16::from_le_bytes(take(2)?.try_into().ok()?))),
            ArgType::U32 => Value::U(u64::from(u32::from_le_bytes(take(4)?.try_into().ok()?))),
            ArgType::U64 => Value::U(u64::from_le_bytes(take(8)?.try_into().ok()?)),
            ArgType::I8 => Value::I(i64::from(take(1)?[0] as i8)),
            ArgType::I16 => Value::I(i64::from(i16::from_le_bytes(take(2)?.try_into().ok()?))),
            ArgType::I32 => Value::I(i64::from(i32::from_le_bytes(take(4)?.try_into().ok()?))),
            ArgType::I64 => Value::I(i64::from_le_bytes(take(8)?.try_into().ok()?)),
            ArgType::Bool => Value::Bool(take(1)?[0] != 0),
            ArgType::F32 => Value::F(f64::from(f32::from_le_bytes(take(4)?.try_into().ok()?))),
            ArgType::F64 => Value::F(f64::from_le_bytes(take(8)?.try_into().ok()?)),
            ArgType::Str => {
                let n = usize::from(take(1)?[0]);
                Value::Str(String::from_utf8_lossy(take(n)?))
            }
        };
        out.push(value);
    }
    bytes.is_empty().then_some(out)
}
