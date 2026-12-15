//! `MIDIFollow.XML` as the old MIDI follow read it (`MidiFollow::parseDefaults`): its CC table into `Converted`, the
//! map holding only its differences from the factory map, and its settings into `Follow.json`.

use super::json::Value;
use super::{Reference, device_reference, firmware_int};
use crate::tree::Node;

/// The map the converted CC table goes in, in the default stack.
pub(super) const CONVERTED: &str = "Converted";

/// The follow channels' tags in the old file and their keys in `Follow.json`.
const CHANNEL_KEYS: [(&str, &str); 19] = [
    ("a", "a"),
    ("b", "b"),
    ("c", "c"),
    ("track_1", "track1"),
    ("track_2", "track2"),
    ("track_3", "track3"),
    ("track_4", "track4"),
    ("track_5", "track5"),
    ("track_6", "track6"),
    ("track_7", "track7"),
    ("track_8", "track8"),
    ("track_9", "track9"),
    ("track_10", "track10"),
    ("track_11", "track11"),
    ("track_12", "track12"),
    ("track_13", "track13"),
    ("track_14", "track14"),
    ("track_15", "track15"),
    ("track_16", "track16"),
];

/// The feedback channel's words in the old file and in `Follow.json`.
const FEEDBACK_CHANNELS: [(&str, &str); 8] = [
    ("none", "none"),
    ("a", "a"),
    ("b", "b"),
    ("c", "c"),
    ("track", "track"),
    ("track_a", "trackAndA"),
    ("track_b", "trackAndB"),
    ("track_c", "trackAndC"),
];

/// The feedback automation's words, the same in both.
const FEEDBACK_AUTOMATION: [&str; 4] = ["disabled", "low", "medium", "high"];

/// The highest MIDI value: a CC outside 0 to it maps nothing (main #5385).
const MAX_MIDI_VALUE: i64 = 127;

/// What `MIDIFollow.XML` converts to.
pub(super) struct Converted {
    /// `Follow.json`'s body.
    pub follow: Value,
    /// `Converted`'s bindings, when the file's CC table differs from the factory map.
    pub mappings: Option<Value>,
}

/// Converts `doc` (none: the card had no `MIDIFollow.XML`, so MIDI follow held its defaults).
pub(super) fn convert(doc: Option<&Node>, reference: &Reference) -> Converted {
    let mut follow = reference.follow_defaults().clone();
    follow.set("flashImported", Value::Bool(false));
    follow.set("legacyNoticeShown", Value::Bool(false));
    let Some(root) = doc.and_then(|d| d.get("defaults")) else {
        return Converted {
            follow,
            mappings: None,
        };
    };
    let mut table = Vec::new();
    for (tag, node) in root.entries() {
        match tag.as_str() {
            "cc_mappings" => table = read_table(node, reference),
            "settings" => read_settings(node, &mut follow),
            _ => {}
        }
    }
    let bindings = differences(&table, reference.factory());
    let mappings = (!bindings.is_empty()).then_some(Value::Array(bindings));
    if mappings.is_some() {
        follow.set("mappings", Value::Array(vec![Value::str(CONVERTED)]));
    }
    Converted { follow, mappings }
}

/// `readDefaultMappingsFromFile`: each tag's CC on the params the tag names (its sound param, then its global one),
/// in the file's order. A param the file does not name follows no CC.
fn read_table(node: &Node, reference: &Reference) -> Vec<(i64, Value)> {
    let mut table = Vec::new();
    for (tag, value) in node.entries() {
        let cc = firmware_int(Some(value));
        if !(0..=MAX_MIDI_VALUE).contains(&cc) {
            continue;
        }
        for scope in ["sound", "global"] {
            if let Some(target) = reference.param(tag, scope) {
                table.push((cc, target));
            }
        }
    }
    table
}

/// The bindings that make the factory map, then `Converted` on top of it, follow as `table` does.
///
/// A target goes in `Converted` when the file gives it other CCs than the factory map does (none: an unbound
/// binding). So that a CC two targets name goes to the one the file wrote last, as the old reader left it, every
/// target the file puts on a CC a converted target takes goes in too, until no more join; `Converted` keeps the
/// file's order.
fn differences(table: &[(i64, Value)], factory: &[(i64, Value)]) -> Vec<Value> {
    let ccs_in = |list: &[(i64, Value)], target: &Value| -> Vec<i64> {
        list.iter()
            .filter(|(_, t)| t == target)
            .map(|(cc, _)| *cc)
            .collect()
    };
    let mut targets: Vec<&Value> = Vec::new();
    for (_, target) in factory.iter().chain(table) {
        if !targets.contains(&target) {
            targets.push(target);
        }
    }
    let mut converted: Vec<&Value> = targets
        .iter()
        .copied()
        .filter(|t| ccs_in(table, t) != ccs_in(factory, t))
        .collect();
    loop {
        let joining: Vec<&Value> = table
            .iter()
            .filter(|(cc, target)| {
                !converted.contains(&target)
                    && table.iter().any(|(other_cc, other)| {
                        other_cc == cc
                            && converted.contains(&other)
                            && scope(other) == scope(target)
                    })
            })
            .map(|(_, target)| target)
            .collect();
        if joining.is_empty() {
            break;
        }
        for target in joining {
            if !converted.contains(&target) {
                converted.push(target);
            }
        }
    }
    let mut bindings: Vec<Value> = table
        .iter()
        .filter(|(_, target)| converted.contains(&target))
        .map(|(cc, target)| binding(Some(*cc), target))
        .collect();
    for target in targets {
        if converted.contains(&target) && ccs_in(table, target).is_empty() {
            bindings.push(binding(None, target));
        }
    }
    bindings
}

fn scope(target: &Value) -> Option<&Value> {
    target.get("scope")
}

/// A follow-channel binding of `cc` to `target`; with no CC, a binding that leaves `target` unbound.
fn binding(cc: Option<i64>, target: &Value) -> Value {
    let control = cc.map_or(Value::Null, |cc| {
        Value::Object(vec![
            ("type".into(), Value::str("cc")),
            ("channel".into(), Value::str("follow")),
            ("number".into(), Value::Int(cc)),
        ])
    });
    Value::Object(vec![
        ("control".into(), control),
        ("target".into(), target.clone()),
    ])
}

/// `readDefaultSettingsFromFile`: the channels, the kit root note, the feedback and the display param popup.
fn read_settings(node: &Node, follow: &mut Value) {
    for (tag, value) in node.entries() {
        match tag.as_str() {
            "channels" => read_channels(value, follow),
            "kit_root_note" => {
                if let Some(note) = value.get("note").map(|n| firmware_int(Some(n)))
                    && (0..=MAX_MIDI_VALUE).contains(&note)
                {
                    follow.set("kitRootNote", Value::Int(note));
                }
            }
            "feedback" => read_feedback(value, follow),
            "display_param" => {
                if let Some(popup) = value.get("popup").and_then(Node::text) {
                    follow.set("displayParamPopup", Value::Bool(popup == "enabled"));
                }
            }
            _ => {}
        }
    }
}

/// `readChannelSettingsFromFile`: each channel's number (1 to 16, 17 the lower zone, 18 the upper; the old reader
/// refused 18, which its writer wrote for the upper zone) and device.
fn read_channels(node: &Node, follow: &mut Value) {
    let mut channels = follow
        .get("channels")
        .cloned()
        .unwrap_or_else(Value::object);
    for (tag, value) in node.entries() {
        let Some((_, key)) = CHANNEL_KEYS.iter().find(|(t, _)| t == tag) else {
            continue;
        };
        let mut channel = Value::Null;
        let mut device = Value::Null;
        for (field, entry) in value.entries() {
            match field.as_str() {
                "channel" => {
                    channel = match firmware_int(Some(entry)) {
                        n @ 1..=16 => Value::Int(n),
                        17 => Value::str("lowerZone"),
                        18 => Value::str("upperZone"),
                        _ => Value::Null,
                    }
                }
                "device" => device = device_reference(entry).unwrap_or(Value::Null),
                _ => {}
            }
        }
        let entry = if channel == Value::Null {
            Value::Null
        } else {
            Value::Object(vec![("channel".into(), channel), ("device".into(), device)])
        };
        channels.set(key, entry);
    }
    follow.set("channels", channels);
}

/// `readFeedbackSettingsFromFile`: a word the old reader did not know leaves the setting as it was.
fn read_feedback(node: &Node, follow: &mut Value) {
    let mut feedback = follow
        .get("feedback")
        .cloned()
        .unwrap_or_else(Value::object);
    for (field, entry) in node.entries() {
        let word = entry.text().unwrap_or_default();
        match field.as_str() {
            "channel" => {
                if let Some((_, json)) = FEEDBACK_CHANNELS.iter().find(|(xml, _)| *xml == word) {
                    feedback.set("channel", Value::str(json));
                }
            }
            "automation" => {
                if FEEDBACK_AUTOMATION.contains(&word) {
                    feedback.set("automation", Value::str(word));
                }
            }
            "filter" => feedback.set("filter", Value::Bool(word == "enabled")),
            _ => {}
        }
    }
    follow.set("feedback", feedback);
}
