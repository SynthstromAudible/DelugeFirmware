//! A clean settings document as the firmware writes one (`src/project/clean_header.h`): the `"deluge"` header naming
//! its kind, schema revision and writer, then the body under its kind.

use super::json::Value;

/// The document of `kind` at schema revision `schema` holding `body`, written by this upgrader.
pub fn document(kind: &str, schema: u32, body: Value) -> String {
    let header = Value::Object(vec![
        ("kind".into(), Value::str(kind)),
        ("schema".into(), Value::Int(i64::from(schema))),
        (
            "firmware".into(),
            Value::Str(format!("deluge-upgrade {}", env!("CARGO_PKG_VERSION"))),
        ),
    ]);
    Value::Object(vec![("deluge".into(), header), (kind.into(), body)]).to_document()
}
