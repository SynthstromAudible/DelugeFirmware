//! The C ABI (`include/deluge_base_events.h`). The device crate's `abi_pin!` and `abi_layout!` hold it to the header.

use core::ffi::c_char;

use crate::Site;
use crate::args::ArgType;
use crate::args::Value;
use crate::render::{field, render_json, render_text};

/// `DelugeEventsSite`.
#[repr(C)]
pub struct DelugeEventsSite {
    pub kind: u8,
    pub level: u8,
    pub arg_count: u8,
    pub reserved: u8,
    pub arg_types: *const u8,
    pub channel: *const c_char,
    pub channel_len: usize,
    pub format: *const c_char,
    pub format_len: usize,
    pub file: *const c_char,
    pub file_len: usize,
    pub line: u32,
}

/// `DelugeEventsValue`.
#[repr(C)]
pub struct DelugeEventsValue {
    pub type_code: u8,
    pub u: u64,
    pub i: i64,
    pub f: f64,
    pub b: bool,
    pub text: *const c_char,
    pub text_len: usize,
}

/// SAFETY: @p p points at @p len readable bytes, or @p len is 0.
unsafe fn bytes<'a>(p: *const u8, len: usize) -> &'a [u8] {
    if len == 0 {
        &[]
    } else {
        unsafe { core::slice::from_raw_parts(p, len) }
    }
}

/// SAFETY: @p site points at a valid `deluge_events_site` whose pointers cover their lengths.
unsafe fn site<'a>(site: *const DelugeEventsSite) -> Site<'a> {
    let s = unsafe { &*site };
    let text = |p: *const c_char, n: usize| {
        core::str::from_utf8(unsafe { bytes(p.cast(), n) }).unwrap_or("<?>")
    };
    Site {
        kind: s.kind,
        level: s.level,
        channel: text(s.channel, s.channel_len),
        format: text(s.format, s.format_len),
        arg_types: unsafe { bytes(s.arg_types, usize::from(s.arg_count)) },
    }
}

fn copy_out(text: &str, out: *mut c_char, capacity: usize) -> usize {
    if capacity > 0 {
        let n = text.len().min(capacity - 1);
        // SAFETY: the caller gave `capacity` writable bytes at `out`.
        unsafe {
            core::ptr::copy_nonoverlapping(text.as_ptr(), out.cast(), n);
            *out.add(n) = 0;
        }
    }
    text.len()
}

/// See `deluge_events_render_text` in the header.
///
/// # Safety
/// The header's contract: valid site, @p args covering @p args_len bytes, @p out covering @p capacity bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_events_render_text(
    s: *const DelugeEventsSite,
    args: *const u8,
    args_len: usize,
    out: *mut c_char,
    capacity: usize,
) -> usize {
    let site = unsafe { site(s) };
    copy_out(
        &render_text(&site, unsafe { bytes(args, args_len) }),
        out,
        capacity,
    )
}

/// See `deluge_events_render_json` in the header.
///
/// # Safety
/// As `deluge_events_render_text`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_events_render_json(
    s: *const DelugeEventsSite,
    args: *const u8,
    args_len: usize,
    out: *mut c_char,
    capacity: usize,
) -> usize {
    let site = unsafe { site(s) };
    copy_out(
        &render_json(&site, unsafe { bytes(args, args_len) }),
        out,
        capacity,
    )
}

/// See `deluge_events_field` in the header. A string field points into @p args, so it is found only when it needed no
/// UTF-8 repair.
///
/// # Safety
/// As `deluge_events_render_text`; @p name covers @p name_len bytes; @p out is writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn deluge_events_field(
    s: *const DelugeEventsSite,
    args: *const u8,
    args_len: usize,
    name: *const c_char,
    name_len: usize,
    out: *mut DelugeEventsValue,
) -> bool {
    let site = unsafe { site(s) };
    let name = core::str::from_utf8(unsafe { bytes(name.cast(), name_len) }).unwrap_or("");
    let mut v = DelugeEventsValue {
        type_code: 0,
        u: 0,
        i: 0,
        f: 0.0,
        b: false,
        text: core::ptr::null(),
        text_len: 0,
    };
    let found = match field(&site, unsafe { bytes(args, args_len) }, name) {
        Some(Value::U(n)) => {
            v.type_code = ArgType::U64 as u8;
            v.u = n;
            true
        }
        Some(Value::I(n)) => {
            v.type_code = ArgType::I64 as u8;
            v.i = n;
            true
        }
        Some(Value::F(f)) => {
            v.type_code = ArgType::F64 as u8;
            v.f = f;
            true
        }
        Some(Value::Bool(b)) => {
            v.type_code = ArgType::Bool as u8;
            v.b = b;
            true
        }
        Some(Value::Str(std::borrow::Cow::Borrowed(t))) => {
            v.type_code = ArgType::Str as u8;
            v.text = t.as_ptr().cast();
            v.text_len = t.len();
            true
        }
        Some(Value::Str(std::borrow::Cow::Owned(_))) | None => false,
    };
    // SAFETY: the caller gave a writable `deluge_events_value`.
    unsafe { out.write(v) };
    found
}
