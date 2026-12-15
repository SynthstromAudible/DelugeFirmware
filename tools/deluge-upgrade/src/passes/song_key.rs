//! A song's key and scales, from main's `rootNote`, `modeNotes` and `scales` to the shape next reads from JSON:
//! `"key": {"tuning": "12-edo", "root", "mode": [pitch classes]}` and `"scales": {"user": [pitch classes],
//! "disabled": [scale ids]}`. Values are read as main's song reader reads them (`song_codec.cpp`).

use crate::scale_ids::BUILT_IN_SCALE_IDS;
use crate::tree::Node;
use crate::upgrade::Context;

/// Pitch classes in an octave of the only tuning main has.
const STEPS_PER_OCTAVE: u8 = 12;

/// The song's key and scales in the tuning-aware shape. The key takes `rootNote`'s place (or `modeNotes`' when there
/// is no root) and holds only what the file had; a song with neither keeps no key, so it loads with the new-song key.
pub fn song_key(doc: &mut Node, _ctx: &mut Context) {
    let Some(entries) = doc.get_mut("song").and_then(Node::entries_mut) else {
        return;
    };
    let root = take(entries, "rootNote");
    let mode = take(entries, "modeNotes");
    let place = match (&root, &mode) {
        (Some((r, _)), Some((m, _))) => Some((*r).min(*m)),
        (Some((r, _)), None) => Some(*r),
        (None, Some((m, _))) => Some(*m),
        (None, None) => None,
    };
    if let Some(place) = place {
        let mut key = vec![("tuning".to_string(), Node::Text("12-edo".into()))];
        // A root that is no number was never read: the key keeps the new-song root. Narrowed to the key's int16, as
        // the reader always has.
        if let Some(root) = root.and_then(|(_, r)| r.int()) {
            key.push(("root".into(), Node::Text((root as i16).to_string())));
        }
        if let Some((_, mode)) = mode {
            key.push(("mode".into(), pitch_class_list(mode_classes(&mode))));
        }
        entries.insert(place.min(entries.len()), ("key".into(), Node::Map(key)));
    }
    if let Some((_, scales)) = entries.iter_mut().find(|(k, _)| k == "scales") {
        convert_scales(scales);
    }
}

/// Removes the first entry named `key`, with the place it had.
fn take(entries: &mut Vec<(String, Node)>, key: &str) -> Option<(usize, Node)> {
    let at = entries.iter().position(|(k, _)| k == key)?;
    Some((at, entries.remove(at).1))
}

/// A value read as the firmware's `int_of`: decimal or `0x` hex, 0 when it is no number.
fn firmware_int(node: &Node) -> i64 {
    node.int().unwrap_or(0)
}

/// The mode's classes as main's reader adds them: each `modeNote` narrowed to a byte, and one at or below the highest
/// so far raised to the highest + 1, one past the octave lowered to its top (`PitchClassSet::add_ascending`).
fn mode_classes(mode_notes: &Node) -> Vec<u8> {
    let mut classes: Vec<u8> = Vec::new();
    for (name, note) in mode_notes.entries() {
        if name != "modeNote" {
            continue;
        }
        let mut pc = firmware_int(note) as u8;
        if let Some(&top) = classes.last()
            && pc <= top
        {
            pc = top.saturating_add(1);
        }
        let pc = pc.min(STEPS_PER_OCTAVE - 1);
        if classes.last() != Some(&pc) {
            classes.push(pc);
        }
    }
    classes
}

/// The classes a bitfield holds (bit n is class n), as `PitchClassSet::from_bits` reads them.
fn bit_classes(bits: i64) -> Vec<u8> {
    let bits = bits as u16;
    (0..STEPS_PER_OCTAVE).filter(|pc| bits & (1 << pc) != 0).collect()
}

fn pitch_class_list(classes: Vec<u8>) -> Node {
    Node::List(classes.into_iter().map(|pc| Node::Text(pc.to_string())).collect())
}

/// `scales`' `userScale` and `disabledPresetScales` bitfields as `user` pitch classes and `disabled` scale ids; any
/// other entry is kept after them.
fn convert_scales(scales: &mut Node) {
    let Some(entries) = scales.entries_mut() else {
        return;
    };
    let mut converted = Vec::new();
    // A bitfield that is no number was never read: the song keeps the new-song value.
    if let Some(user) = take(entries, "userScale").and_then(|(_, u)| u.int()) {
        converted.push(("user".to_string(), pitch_class_list(bit_classes(user))));
    }
    if let Some(disabled) = take(entries, "disabledPresetScales").and_then(|(_, d)| d.int()) {
        // Bits past the built-in scales are dropped, as `ScaleRegistry::set_from_bits` drops them.
        let bits = disabled as u64;
        let ids = BUILT_IN_SCALE_IDS
            .iter()
            .enumerate()
            .filter(|(bit, _)| bits & (1 << bit) != 0)
            .map(|(_, id)| Node::Text((*id).to_string()))
            .collect();
        converted.push(("disabled".to_string(), Node::List(ids)));
    }
    converted.append(entries);
    *entries = converted;
}
