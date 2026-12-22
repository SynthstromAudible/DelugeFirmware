use deluge_base_events::{
    FormatError, Hint, Piece, Site, Value, event_name, field, parse, render_json, render_text,
};

fn site<'a>(format: &'a str, types: &'a [u8]) -> Site<'a> {
    Site {
        kind: 1,
        level: 2,
        channel: "storage",
        format,
        arg_types: types,
    }
}

// The grammar table; tests/unit/base/site/site_text_spec.cpp holds the same rows.
#[test]
fn parses_the_shared_grammar_table() {
    assert_eq!(parse("plain").unwrap(), vec![Piece::Text("plain")]);
    assert_eq!(
        parse("a {} b").unwrap(),
        vec![
            Piece::Text("a "),
            Piece::Arg {
                name: None,
                hint: Hint::None
            },
            Piece::Text(" b")
        ]
    );
    assert_eq!(
        parse("{count:x}").unwrap(),
        vec![Piece::Arg {
            name: Some("count"),
            hint: Hint::LowerHex
        }]
    );
    assert_eq!(
        parse("{{}}").unwrap(),
        vec![Piece::Text("{"), Piece::Text("}")]
    );
    assert_eq!(
        parse("{:ms}").unwrap(),
        vec![Piece::Arg {
            name: None,
            hint: Hint::Millis
        }]
    );
    assert_eq!(parse("}"), Err(FormatError::LoneClose));
    assert_eq!(parse("{"), Err(FormatError::Unclosed));
    assert_eq!(parse("{1a}"), Err(FormatError::BadName));
    assert_eq!(parse("{:q}"), Err(FormatError::UnknownHint));
    assert_eq!(parse("{a} {a}"), Err(FormatError::DuplicateName));
}

#[test]
fn renders_every_type_and_hint() {
    // u32 7, i16 -2, bool true, f32 1.5, str "ok", u8 255 (x), u64 300 (ms)
    let types = [3u8, 6, 9, 10, 12, 1, 4];
    let mut bytes = vec![];
    bytes.extend_from_slice(&7u32.to_le_bytes());
    bytes.extend_from_slice(&(-2i16).to_le_bytes());
    bytes.push(1);
    bytes.extend_from_slice(&1.5f32.to_le_bytes());
    bytes.extend_from_slice(&[2, b'o', b'k']);
    bytes.push(255);
    bytes.extend_from_slice(&300u64.to_le_bytes());
    let s = site("{} {} {} {} {} {:x} {:ms}", &types);
    assert_eq!(render_text(&s, &bytes), "7 -2 true 1.5 ok 0xff 300 ms");
}

#[test]
fn marks_malformed_arguments_instead_of_failing() {
    let s = site("n={}", &[3]);
    assert_eq!(render_text(&s, &[1, 2]), "<malformed arguments> n={}");
}

#[test]
fn finds_fields_by_name_and_by_index() {
    let s = site("loaded {count} in {}", &[3, 3]);
    let bytes = [5u32.to_le_bytes(), 9u32.to_le_bytes()].concat();
    assert_eq!(field(&s, &bytes, "count"), Some(Value::U(5)));
    assert_eq!(field(&s, &bytes, "1"), Some(Value::U(9)));
    assert_eq!(field(&s, &bytes, "missing"), None);
}

#[test]
fn renders_json_with_field_names() {
    let s = site("loaded {count} \"x\"", &[3]);
    assert_eq!(
        render_json(&s, &5u32.to_le_bytes()),
        r#"{"channel":"storage","level":"info","text":"loaded 5 \"x\"","fields":{"count":5}}"#
    );
}

#[test]
fn an_event_is_named_by_its_formats_first_word() {
    assert_eq!(
        event_name("STREAM-BENCH-PHASE phase={phase}"),
        Some("STREAM-BENCH-PHASE")
    );
    assert_eq!(event_name("MEM sram={sram}"), Some("MEM"));
    assert_eq!(event_name("BOOT-MAIN-LOOP"), Some("BOOT-MAIN-LOOP"));
    assert_eq!(event_name("loaded {} samples"), None);
    assert_eq!(event_name("X y"), None);
    assert_eq!(event_name("{n} BENCH"), None);
    assert_eq!(event_name("BENCH{n}"), None);
    assert_eq!(event_name(""), None);
}

#[test]
fn json_names_the_event_after_its_level() {
    let s = site("BENCH-DONE cases={cases}", &[3]);
    assert_eq!(
        render_json(&s, &7u32.to_le_bytes()),
        r#"{"channel":"storage","level":"info","event":"BENCH-DONE","text":"BENCH-DONE cases=7","fields":{"cases":7}}"#
    );
}

mod profile_kinds {
    use deluge_base_events::{KIND_COUNTER, KIND_SPAN, KIND_STAT, Site, render};

    const U32: u8 = 3;
    const U64: u8 = 4;
    const STR: u8 = 12;

    fn site<'a>(kind: u8, format: &'a str, arg_types: &'a [u8]) -> Site<'a> {
        Site {
            kind,
            level: 0,
            channel: "audio",
            format,
            arg_types,
        }
    }

    fn stat_payload(count: u32, min: u32, max: u32, sum: u64) -> Vec<u8> {
        let mut p = Vec::new();
        for v in [count, min, max] {
            p.extend_from_slice(&v.to_le_bytes());
        }
        p.extend_from_slice(&sum.to_le_bytes());
        p
    }

    #[test]
    fn a_span_begin_names_its_slice_from_its_arguments_and_ends_with_the_context() {
        let s = site(KIND_SPAN, "output {name}", &[STR]);
        let payload = [4, b'K', b'i', b'c', b'k', 2];
        assert_eq!(
            render::span_parts(&payload),
            Some((&payload[..5], 2, false))
        );
        assert_eq!(render::render_text(&s, &payload), "output Kick");
        assert_eq!(
            deluge_base_events::field(&s, &payload, "name"),
            Some(deluge_base_events::Value::Str("Kick".into()))
        );
    }

    #[test]
    fn a_span_end_is_its_context_byte_with_the_top_bit_set() {
        let s = site(KIND_SPAN, "block", &[]);
        assert_eq!(render::span_parts(&[0x82]), Some((&[][..], 2, true)));
        assert_eq!(render::render_text(&s, &[0x82]), "");
    }

    #[test]
    fn a_span_end_with_arguments_is_malformed() {
        assert_eq!(render::span_parts(&[1, 0x82]), None);
        assert_eq!(render::span_parts(&[]), None);
    }

    #[test]
    fn a_span_renders_its_context_and_end_in_json() {
        let s = site(KIND_SPAN, "block", &[]);
        let begin = render::render_json(&s, &[2]);
        assert!(
            begin.contains(r#""context":2"#) && begin.contains(r#""end":false"#),
            "{begin}"
        );
        assert!(begin.contains(r#""text":"block""#), "{begin}");
        let end = render::render_json(&s, &[0x82]);
        assert!(end.contains(r#""end":true"#), "{end}");
    }

    #[test]
    fn a_counter_renders_its_name_and_value() {
        let s = site(KIND_COUNTER, "refill queue", &[U32]);
        assert_eq!(
            render::render_text(&s, &7u32.to_le_bytes()),
            "refill queue 7"
        );
        let json = render::render_json(&s, &7u32.to_le_bytes());
        assert!(json.contains(r#""fields":{"value":7}"#), "{json}");
    }

    #[test]
    fn a_stat_renders_count_min_max_and_mean() {
        let s = site(KIND_STAT, "voice render", &[U32, U32, U32, U64]);
        let p = stat_payload(4, 10, 40, 100);
        assert_eq!(
            render::render_text(&s, &p),
            "voice render count=4 min=10 max=40 mean=25"
        );
        let json = render::render_json(&s, &p);
        assert!(
            json.contains(r#""fields":{"count":4,"min":10,"max":40,"sum":100}"#),
            "{json}"
        );
    }

    #[test]
    fn a_stat_with_no_samples_has_a_zero_mean() {
        let s = site(KIND_STAT, "voice render", &[U32, U32, U32, U64]);
        assert_eq!(
            render::render_text(&s, &stat_payload(0, 0, 0, 0)),
            "voice render count=0 min=0 max=0 mean=0"
        );
    }
}
