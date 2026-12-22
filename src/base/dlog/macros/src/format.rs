//! A site's format text: checked against the events grammar (`deluge_base_events::format`, the one C++ follows) and
//! counted; and any text made safe for an `.ascii` directive inside an `asm!` template.

use deluge_base_events::{FormatError, Piece};

/// The number of placeholders in @p format, or why the grammar rejects it.
pub fn placeholders(format: &str) -> Result<usize, String> {
    match deluge_base_events::parse(format) {
        Ok(pieces) => Ok(pieces
            .iter()
            .filter(|p| matches!(p, Piece::Arg { .. }))
            .count()),
        Err(e) => Err(match e {
            FormatError::LoneClose => "a `}` with no `{`: write `}}` for a literal brace".into(),
            FormatError::Unclosed => "a `{` with no `}`: write `{{` for a literal brace".into(),
            FormatError::BadName => "a placeholder's name must be an identifier".into(),
            FormatError::UnknownHint => "unknown hint: one of x, X, b, us, ms".into(),
            FormatError::DuplicateName => "two placeholders share a name".into(),
        }),
    }
}

/// @p text as the inside of an `.ascii "…"` directive in an `asm!` template: the assembler's escapes for quotes,
/// backslashes and bytes outside printable ASCII, then `asm!`'s doubled braces.
pub fn asm_ascii(text: &str) -> String {
    let mut out = String::new();
    for &b in text.as_bytes() {
        match b {
            b'"' => out.push_str("\\\""),
            b'\\' => out.push_str("\\\\"),
            b'{' => out.push_str("{{"),
            b'}' => out.push_str("}}"),
            0x20..=0x7e => out.push(char::from(b)),
            _ => out.push_str(&format!("\\{b:03o}")),
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn placeholders_follow_the_events_grammar() {
        assert_eq!(placeholders("n={} {{x}} {count} {:ms}"), Ok(3));
        assert!(placeholders("{n").is_err());
        assert!(placeholders("{:q}").is_err());
        assert!(placeholders("{a} {a}").is_err());
    }

    #[test]
    fn asm_text_escapes_quotes_backslashes_braces_and_bytes() {
        assert_eq!(asm_ascii("n={} \"q\" a\\b"), "n={{}} \\\"q\\\" a\\\\b");
        assert_eq!(asm_ascii("é\n"), "\\303\\251\\012");
    }
}
