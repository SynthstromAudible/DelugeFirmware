//! The format grammar: `{{` and `}}` are literal braces; a placeholder is `{`, an optional identifier name, an
//! optional `:` and hint, and `}`. The C++ parser (`deluge.base.site:text`) implements the same grammar.

/// How a placeholder's value is shown.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Hint {
    None,
    LowerHex,
    UpperHex,
    Binary,
    Micros,
    Millis,
}

/// A run of literal text or one placeholder.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Piece<'a> {
    Text(&'a str),
    Arg { name: Option<&'a str>, hint: Hint },
}

/// Why a format text is rejected.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FormatError {
    LoneClose,
    Unclosed,
    BadName,
    UnknownHint,
    DuplicateName,
}

fn is_ident(name: &str) -> bool {
    let mut chars = name.chars();
    chars
        .next()
        .is_some_and(|c| c.is_ascii_alphabetic() || c == '_')
        && chars.all(|c| c.is_ascii_alphanumeric() || c == '_')
}

fn hint_named(hint: &str) -> Option<Hint> {
    Some(match hint {
        "" => Hint::None,
        "x" => Hint::LowerHex,
        "X" => Hint::UpperHex,
        "b" => Hint::Binary,
        "us" => Hint::Micros,
        "ms" => Hint::Millis,
        _ => return None,
    })
}

/// Split @p format into text runs and placeholders.
pub fn parse(format: &str) -> Result<Vec<Piece<'_>>, FormatError> {
    let mut pieces = Vec::new();
    let mut names: Vec<&str> = Vec::new();
    let bytes = format.as_bytes();
    let (mut i, mut text_start) = (0, 0);
    while i < bytes.len() {
        match bytes[i] {
            b'{' | b'}' if bytes.get(i + 1) == Some(&bytes[i]) => {
                if text_start < i {
                    pieces.push(Piece::Text(&format[text_start..i]));
                }
                pieces.push(Piece::Text(&format[i..i + 1]));
                i += 2;
                text_start = i;
            }
            b'}' => return Err(FormatError::LoneClose),
            b'{' => {
                if text_start < i {
                    pieces.push(Piece::Text(&format[text_start..i]));
                }
                let close = format[i + 1..].find('}').ok_or(FormatError::Unclosed)? + i + 1;
                let inside = &format[i + 1..close];
                let (name, hint) = inside.split_once(':').unwrap_or((inside, ""));
                if !name.is_empty() {
                    if !is_ident(name) {
                        return Err(FormatError::BadName);
                    }
                    if names.contains(&name) {
                        return Err(FormatError::DuplicateName);
                    }
                    names.push(name);
                }
                let hint = hint_named(hint).ok_or(FormatError::UnknownHint)?;
                pieces.push(Piece::Arg {
                    name: (!name.is_empty()).then_some(name),
                    hint,
                });
                i = close + 1;
                text_start = i;
            }
            _ => i += 1,
        }
    }
    if text_start < bytes.len() {
        pieces.push(Piece::Text(&format[text_start..]));
    }
    Ok(pieces)
}
