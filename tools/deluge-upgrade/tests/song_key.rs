//! A song's key and scales, rewritten from main's mirrored `rootNote`, `modeNotes` and `scales` into the
//! tuning-aware shape the firmware reads from JSON.

use deluge_upgrade::passes::song_key::song_key;
use deluge_upgrade::report::Report;
use deluge_upgrade::tree::Node;
use deluge_upgrade::upgrade::Context;
use std::path::Path;

/// The song's JSON, whitespace removed, after the pass.
fn upgraded(xml: &str) -> String {
    let mut doc = Node::parse_xml(xml).unwrap();
    let mut report = Report::default();
    let mut ctx = Context::new(Path::new("t.XML"), None, &mut report);
    song_key(&mut doc, &mut ctx);
    doc.to_json().split_whitespace().collect()
}

#[test]
fn writes_the_key_with_its_tuning() {
    let json = upgraded(
        r#"<song rootNote="2" swingAmount="0"><modeNotes><modeNote>0</modeNote><modeNote>2</modeNote><modeNote>4</modeNote><modeNote>5</modeNote><modeNote>7</modeNote><modeNote>9</modeNote><modeNote>11</modeNote></modeNotes></song>"#,
    );
    assert_eq!(
        json,
        r#"{"song":{"key":{"tuning":"12-edo","root":2,"mode":[0,2,4,5,7,9,11]},"swingAmount":0}}"#
    );
}

#[test]
fn reads_out_of_order_mode_notes_as_the_firmware_does() {
    // Each note at or below the highest so far becomes the highest + 1 (PitchClassSet::add_ascending).
    let json = upgraded(
        r#"<song rootNote="0"><modeNotes><modeNote>0</modeNote><modeNote>4</modeNote><modeNote>2</modeNote></modeNotes></song>"#,
    );
    assert!(json.contains(r#""mode":[0,4,5]"#), "{json}");
}

#[test]
fn keeps_a_root_outside_the_octave() {
    let json =
        upgraded(r#"<song rootNote="-3"><modeNotes><modeNote>0</modeNote></modeNotes></song>"#);
    assert!(
        json.contains(r#""key":{"tuning":"12-edo","root":-3,"mode":[0]}"#),
        "{json}"
    );
}

#[test]
fn names_the_disabled_scales_by_id() {
    // Bits 2 and 15: the third and last built-in scales.
    let json = upgraded(
        r#"<song><scales><userScale>0</userScale><disabledPresetScales>32772</disabledPresetScales></scales></song>"#,
    );
    assert!(
        json.contains(r#""disabled":["dorian","hirajoshi"]"#),
        "{json}"
    );
}

#[test]
fn ignores_disabled_bits_past_the_built_in_scales() {
    let json = upgraded(
        r#"<song><scales><disabledPresetScales>65537</disabledPresetScales></scales></song>"#,
    );
    assert!(json.contains(r#""disabled":["major"]"#), "{json}");
}

#[test]
fn writes_the_user_scale_as_pitch_classes() {
    let json = upgraded(
        r#"<song><scales><userScale>1189</userScale><disabledPresetScales>0</disabledPresetScales></scales></song>"#,
    );
    assert!(
        json.contains(r#""scales":{"user":[0,2,5,7,10],"disabled":[]}"#),
        "{json}"
    );
}

#[test]
fn reads_numbers_as_main_read_them() {
    // Main's stringToInt: an optional '-' and a decimal prefix; text with no leading digit is 0 (hex, '+' and
    // whitespace included).
    for (root, read) in [
        ("C", 0),
        ("0x5", 0),
        ("1.5", 1),
        ("7abc", 7),
        (" 3", 0),
        ("+3", 0),
        ("-3", -3),
    ] {
        let json = upgraded(&format!(r#"<song rootNote="{root}"/>"#));
        assert!(
            json.contains(&format!(r#""key":{{"tuning":"12-edo","root":{read}}}"#)),
            "{root}: {json}"
        );
    }
    let json = upgraded(
        r#"<song rootNote="0"><modeNotes><modeNote>0x5</modeNote><modeNote>7</modeNote></modeNotes><scales><userScale>x</userScale><disabledPresetScales>x</disabledPresetScales></scales></song>"#,
    );
    assert!(
        json.contains(r#""key":{"tuning":"12-edo","root":0,"mode":[0,7]}"#),
        "{json}"
    );
    assert!(
        json.contains(r#""scales":{"user":[],"disabled":[]}"#),
        "{json}"
    );
}

#[test]
fn wraps_an_overlong_number_as_main_did() {
    // 4294967298 wraps to 2 in main's uint32 accumulator; past int32 the root narrows to the key's int16
    let json = upgraded(r#"<song rootNote="4294967298"/>"#);
    assert!(json.contains(r#""root":2"#), "{json}");
}

#[test]
fn keeps_a_song_without_a_key_as_it_is() {
    let xml = r#"<song swingAmount="3"><reverb roomSize="1"/></song>"#;
    let expected: String = Node::parse_xml(xml)
        .unwrap()
        .to_json()
        .split_whitespace()
        .collect();
    assert_eq!(upgraded(xml), expected);
}

#[test]
fn leaves_other_documents_alone() {
    let xml = r#"<sound rootNote="2"><modeNotes><modeNote>0</modeNote></modeNotes></sound>"#;
    let expected: String = Node::parse_xml(xml)
        .unwrap()
        .to_json()
        .split_whitespace()
        .collect();
    assert_eq!(upgraded(xml), expected);
}
