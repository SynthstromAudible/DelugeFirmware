//! A reader of JSON (RFC 8259), for build scripts that use only `std`.

use std::iter::Peekable;
use std::str::Chars;

/// How deep arrays and objects may be nested.
const DEEPEST: usize = 64;

#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Null,
    Bool(bool),
    Number(f64),
    Text(String),
    Array(Vec<Value>),
    Object(Vec<(String, Value)>),
}

impl Value {
    pub fn parse(text: &str) -> Result<Value, String> {
        let mut reader = Reader(text.chars().peekable());
        let value = reader.value(0)?;
        match reader.next() {
            None => Ok(value),
            Some(c) => Err(format!("`{c}` after the end of the JSON")),
        }
    }

    /// The value of `key` in an object.
    pub fn get(&self, key: &str) -> Option<&Value> {
        let Value::Object(entries) = self else {
            return None;
        };
        entries
            .iter()
            .find(|(name, _)| name == key)
            .map(|(_, value)| value)
    }

    pub fn array(&self) -> Option<&[Value]> {
        if let Value::Array(values) = self {
            Some(values)
        } else {
            None
        }
    }

    pub fn text(&self) -> Option<&str> {
        if let Value::Text(text) = self {
            Some(text)
        } else {
            None
        }
    }

    pub fn number(&self) -> Option<f64> {
        if let Value::Number(number) = self {
            Some(*number)
        } else {
            None
        }
    }
}

struct Reader<'a>(Peekable<Chars<'a>>);

impl Reader<'_> {
    /// The next character that is not white space.
    fn next(&mut self) -> Option<char> {
        while self
            .0
            .next_if(|c| matches!(c, ' ' | '\t' | '\n' | '\r'))
            .is_some()
        {}
        self.0.next()
    }

    fn peek(&mut self) -> Option<char> {
        while self
            .0
            .next_if(|c| matches!(c, ' ' | '\t' | '\n' | '\r'))
            .is_some()
        {}
        self.0.peek().copied()
    }

    fn expect(&mut self, wanted: char) -> Result<(), String> {
        match self.next() {
            Some(c) if c == wanted => Ok(()),
            other => Err(format!("expected `{wanted}`, found {other:?}")),
        }
    }

    fn value(&mut self, depth: usize) -> Result<Value, String> {
        if depth > DEEPEST {
            return Err("it is nested too deeply".into());
        }
        match self.peek().ok_or("the JSON ends too early")? {
            '{' => {
                let entry = |reader: &mut Self| {
                    let key = reader.string()?;
                    reader.expect(':')?;
                    Ok((key, reader.value(depth + 1)?))
                };
                Ok(Value::Object(self.list('{', '}', entry)?))
            }
            '[' => Ok(Value::Array(
                self.list('[', ']', |reader| reader.value(depth + 1))?,
            )),
            '"' => Ok(Value::Text(self.string()?)),
            _ => self.word(),
        }
    }

    fn list<T>(
        &mut self,
        open: char,
        close: char,
        item: impl Fn(&mut Self) -> Result<T, String>,
    ) -> Result<Vec<T>, String> {
        self.expect(open)?;
        let mut items = Vec::new();
        if self.peek() == Some(close) {
            self.next();
            return Ok(items);
        }
        loop {
            items.push(item(self)?);
            match self.next() {
                Some(',') => {}
                Some(c) if c == close => return Ok(items),
                other => return Err(format!("expected `,` or `{close}`, found {other:?}")),
            }
        }
    }

    fn string(&mut self) -> Result<String, String> {
        self.expect('"')?;
        let mut text = String::new();
        loop {
            match self.0.next().ok_or("a string does not end")? {
                '"' => return Ok(text),
                '\\' => text.push(self.escape()?),
                c if c < ' ' => return Err("a control character in a string".into()),
                c => text.push(c),
            }
        }
    }

    fn escape(&mut self) -> Result<char, String> {
        Ok(match self.0.next().ok_or("a string does not end")? {
            'b' => '\u{8}',
            'f' => '\u{c}',
            'n' => '\n',
            'r' => '\r',
            't' => '\t',
            c @ ('"' | '\\' | '/') => c,
            'u' => {
                let first = self.code_unit()?;
                // A character beyond the first 65536 is written as two halves.
                let code = if (0xD800..0xDC00).contains(&first) {
                    if (self.0.next(), self.0.next()) != (Some('\\'), Some('u')) {
                        return Err("half a character".into());
                    }
                    let second = self
                        .code_unit()?
                        .checked_sub(0xDC00)
                        .filter(|low| *low < 0x400);
                    0x10000 + ((first - 0xD800) << 10) + second.ok_or("half a character")?
                } else {
                    first
                };
                char::from_u32(code).ok_or("half a character")?
            }
            c => return Err(format!("the unknown escape `\\{c}`")),
        })
    }

    fn code_unit(&mut self) -> Result<u32, String> {
        let digits = (0..4).map(|_| self.0.next().and_then(|c| c.to_digit(16)));
        let unit = digits
            .reduce(|all, digit| Some(all? * 16 + digit?))
            .flatten();
        unit.ok_or_else(|| "a `\\u` without four digits".into())
    }

    fn word(&mut self) -> Result<Value, String> {
        let mut word = String::new();
        while let Some(c) = self
            .0
            .next_if(|c| c.is_ascii_alphanumeric() || "+-.".contains(*c))
        {
            word.push(c);
        }
        let is_number = word.starts_with(|c: char| c == '-' || c.is_ascii_digit());
        match word.as_str() {
            "null" => Ok(Value::Null),
            "true" => Ok(Value::Bool(true)),
            "false" => Ok(Value::Bool(false)),
            _ if is_number => word
                .parse()
                .map(Value::Number)
                .map_err(|_| format!("`{word}` is no number")),
            _ => Err(format!("`{word}` is no value")),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_every_kind_of_value() {
        let value = Value::parse(" {\"a\" : [ 1, -2.5e1,true , false,null], \"b\":{}, \"c\":[] } ")
            .unwrap();
        let a = [
            Value::Number(1.0),
            Value::Number(-25.0),
            Value::Bool(true),
            Value::Bool(false),
            Value::Null,
        ];
        assert_eq!(value.get("a").and_then(Value::array), Some(&a[..]));
        assert_eq!(value.get("b"), Some(&Value::Object(vec![])));
        assert_eq!(value.get("c").and_then(Value::array), Some(&[][..]));
        assert_eq!(value.get("d"), None);
    }

    #[test]
    fn reads_escapes() {
        let value = Value::parse(r#""\"\\\/\n\u00e9\ud83c\udfb5é""#).unwrap();
        assert_eq!(value.text(), Some("\"\\/\n\u{e9}\u{1f3b5}\u{e9}"));
    }

    #[test]
    fn refuses_what_is_not_json() {
        let deep = "[".repeat(1000);
        for text in [
            "",
            "{",
            "[1,]",
            "[1 2]",
            "{\"a\"}",
            "{a:1}",
            "\"a",
            "\"\\x\"",
            "\"\\ud83c\"",
            "\"\\u12\"",
            "1 1",
            "nul",
            "-",
            &deep,
        ] {
            assert!(Value::parse(text).is_err(), "{text:.20}");
        }
    }
}
