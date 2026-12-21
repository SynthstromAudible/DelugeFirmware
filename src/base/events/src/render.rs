//! Text, JSON and single-field views of one event.

use std::fmt::Write;

use crate::args::{Value, decode_args};
use crate::format::{Hint, Piece, parse};
use crate::{KIND_CONTRACT, KIND_COUNTER, KIND_SPAN, KIND_STAT, LEVEL_NAMES, Site};

fn write_value(out: &mut String, value: &Value, hint: Hint) {
    let _ = match (value, hint) {
        (Value::U(n), Hint::LowerHex) => write!(out, "{n:#x}"),
        (Value::U(n), Hint::UpperHex) => write!(out, "{n:#X}"),
        (Value::U(n), Hint::Binary) => write!(out, "{n:#b}"),
        (Value::I(n), Hint::LowerHex) => write!(out, "{n:#x}"),
        (Value::I(n), Hint::UpperHex) => write!(out, "{n:#X}"),
        (Value::I(n), Hint::Binary) => write!(out, "{n:#b}"),
        (Value::U(n), Hint::Micros) => write!(out, "{n} us"),
        (Value::I(n), Hint::Micros) => write!(out, "{n} us"),
        (Value::U(n), Hint::Millis) => write!(out, "{n} ms"),
        (Value::I(n), Hint::Millis) => write!(out, "{n} ms"),
        (Value::U(n), _) => write!(out, "{n}"),
        (Value::I(n), _) => write!(out, "{n}"),
        (Value::F(f), _) => write!(out, "{f}"),
        (Value::Bool(b), _) => write!(out, "{b}"),
        (Value::Str(s), _) => write!(out, "{s}"),
    };
}

/// A span frame's payload as (its arguments, its context id, whether it ends the span): the platform appends the
/// context byte, its top bit set on the end frame, which carries no arguments.
pub fn span_parts(bytes: &[u8]) -> Option<(&[u8], u8, bool)> {
    let (&last, args) = bytes.split_last()?;
    let end = last & 0x80 != 0;
    if end && !args.is_empty() {
        return None;
    }
    Some((args, last & 0x7f, end))
}

/// A stat frame's payload: count, min, max, sum.
pub fn stat_parts(bytes: &[u8]) -> Option<(u32, u32, u32, u64)> {
    if bytes.len() != 20 {
        return None;
    }
    let word = |i: usize| u32::from_le_bytes([bytes[i], bytes[i + 1], bytes[i + 2], bytes[i + 3]]);
    let mut sum = [0u8; 8];
    sum.copy_from_slice(&bytes[12..20]);
    Some((word(0), word(4), word(8), u64::from_le_bytes(sum)))
}

/// A stat's mean, 0 when it has no samples.
fn mean(count: u32, sum: u64) -> u64 {
    if count == 0 {
        0
    } else {
        sum / u64::from(count)
    }
}

/// The event as one line of text: a span's begin its slice name and its end nothing, a counter its name and value, a
/// stat its name and summary, anything else its format with its arguments.
pub fn render_text(site: &Site, bytes: &[u8]) -> String {
    match site.kind {
        KIND_SPAN => match span_parts(bytes) {
            Some((_, _, true)) => String::new(),
            Some((args, _, false)) => format_text(site, args),
            None => format!("<malformed span> {}", site.format),
        },
        KIND_COUNTER => match decode_args(site.arg_types, bytes).as_deref() {
            Some([value]) => {
                let mut out = format!("{} ", site.format);
                write_value(&mut out, value, Hint::None);
                out
            }
            _ => format!("<malformed counter> {}", site.format),
        },
        KIND_STAT => match stat_parts(bytes) {
            Some((count, min, max, sum)) => format!(
                "{} count={count} min={min} max={max} mean={}",
                site.format,
                mean(count, sum)
            ),
            None => format!("<malformed stat> {}", site.format),
        },
        _ => format_text(site, bytes),
    }
}

/// The site's format with @p bytes' arguments in its placeholders.
fn format_text(site: &Site, bytes: &[u8]) -> String {
    let Ok(pieces) = parse(site.format) else {
        return format!("<bad format> {}", site.format);
    };
    let Some(values) = decode_args(site.arg_types, bytes) else {
        return format!("<malformed arguments> {}", site.format);
    };
    let mut out = String::new();
    let mut next = values.iter();
    for piece in &pieces {
        match piece {
            Piece::Text(t) => out.push_str(t),
            Piece::Arg { hint, .. } => match next.next() {
                Some(v) => write_value(&mut out, v, *hint),
                None => out.push_str("<missing>"),
            },
        }
    }
    out
}

/// The argument a placeholder named @p name (or numbered @p name, for an unnamed one) carries; a span's begin frame
/// answers from its arguments, before its context byte.
pub fn field<'a>(site: &Site, bytes: &'a [u8], name: &str) -> Option<Value<'a>> {
    let pieces = parse(site.format).ok()?;
    let args = if site.kind == KIND_SPAN {
        span_parts(bytes)?.0
    } else {
        bytes
    };
    let values = decode_args(site.arg_types, args)?;
    let index = pieces
        .iter()
        .filter_map(|p| match p {
            Piece::Arg { name, .. } => Some(*name),
            Piece::Text(_) => None,
        })
        .enumerate()
        .find(|(i, n)| *n == Some(name) || (n.is_none() && i.to_string() == name))?
        .0;
    values.into_iter().nth(index)
}

/// Appends @p s to @p out as a JSON string literal.
pub fn json_string(out: &mut String, s: &str) {
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            c if u32::from(c) < 0x20 => {
                let _ = write!(out, "\\u{:04x}", u32::from(c));
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

fn json_value(out: &mut String, value: &Value) {
    match value {
        Value::Str(s) => json_string(out, s),
        Value::F(f) if !f.is_finite() => json_string(out, &f.to_string()),
        other => write_value(out, other, Hint::None),
    }
}

/// The event a format (or a Rust `log` message) names: its first word, when that is capitals, digits and dashes and
/// at least two characters long. Tools find events by it, as site ids change with every build.
pub fn event_name(text: &str) -> Option<&str> {
    let word = text.split(' ').next()?;
    let mut chars = word.chars();
    let first = chars.next()?;
    (word.len() >= 2
        && first.is_ascii_uppercase()
        && chars.all(|c| c.is_ascii_uppercase() || c.is_ascii_digit() || c == '-'))
    .then_some(word)
}

/// The event as one JSON object: channel, level, rendered text and every argument by name (or index).
pub fn render_json(site: &Site, bytes: &[u8]) -> String {
    let mut out = String::from("{\"channel\":");
    json_string(&mut out, site.channel);
    out.push_str(",\"level\":");
    json_string(
        &mut out,
        LEVEL_NAMES
            .get(usize::from(site.level))
            .copied()
            .unwrap_or("?"),
    );
    // A violation is the CONTRACT event whatever its message; the message's E-code stays in its text.
    let event = if site.kind == KIND_CONTRACT {
        Some("CONTRACT")
    } else {
        event_name(site.format)
    };
    if let Some(name) = event {
        out.push_str(",\"event\":");
        json_string(&mut out, name);
    }
    out.push_str(",\"text\":");
    json_string(&mut out, &render_text(site, bytes));
    let mut args = bytes;
    match site.kind {
        KIND_SPAN => {
            if let Some((span_args, context, end)) = span_parts(bytes) {
                let _ = write!(out, ",\"context\":{context},\"end\":{end}");
                args = span_args;
            }
        }
        KIND_COUNTER => {
            out.push_str(",\"fields\":{");
            if let Some([value]) = decode_args(site.arg_types, bytes).as_deref() {
                out.push_str("\"value\":");
                json_value(&mut out, value);
            }
            out.push_str("}}");
            return out;
        }
        KIND_STAT => {
            out.push_str(",\"fields\":{");
            if let Some((count, min, max, sum)) = stat_parts(bytes) {
                let _ = write!(
                    out,
                    "\"count\":{count},\"min\":{min},\"max\":{max},\"sum\":{sum}"
                );
            }
            out.push_str("}}");
            return out;
        }
        _ => {}
    }
    out.push_str(",\"fields\":{");
    if let (Ok(pieces), Some(values)) = (parse(site.format), decode_args(site.arg_types, args)) {
        let names = pieces.iter().filter_map(|p| match p {
            Piece::Arg { name, .. } => Some(*name),
            Piece::Text(_) => None,
        });
        for (i, (name, value)) in names.zip(values.iter()).enumerate() {
            if i > 0 {
                out.push(',');
            }
            json_string(&mut out, &name.map_or_else(|| i.to_string(), str::to_owned));
            out.push(':');
            json_value(&mut out, value);
        }
    }
    out.push_str("}}");
    out
}
