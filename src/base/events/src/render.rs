//! Text, JSON and single-field views of one event.

use std::fmt::Write;

use crate::args::{Value, decode_args};
use crate::format::{Hint, Piece, parse};
use crate::{KIND_CONTRACT, LEVEL_NAMES, Site};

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

/// The event as one line of text.
pub fn render_text(site: &Site, bytes: &[u8]) -> String {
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

/// The argument a placeholder named @p name (or numbered @p name, for an unnamed one) carries.
pub fn field<'a>(site: &Site, bytes: &'a [u8], name: &str) -> Option<Value<'a>> {
    let pieces = parse(site.format).ok()?;
    let values = decode_args(site.arg_types, bytes)?;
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
    out.push_str(",\"fields\":{");
    if let (Ok(pieces), Some(values)) = (parse(site.format), decode_args(site.arg_types, bytes)) {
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
