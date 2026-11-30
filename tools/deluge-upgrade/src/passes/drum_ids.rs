//! A kit clip row names its drum by the drum's id (`drumId`), where older files name it by its position among the
//! kit's drums (`drumIndex`). Runs last: every earlier pass reads the position form.

use crate::passes::params::{clip_ref, for_each_clip, names};
use crate::tree::Node;
use crate::upgrade::Context;

/// Gives every kit drum without an id one, above every drum id the song holds, in document order, as a load would
/// mint them; then rewrites each kit clip row's `drumIndex` as the id of the drum at that position. A position past
/// the kit's drums names its first drum, as the firmware's reader did, and is reported; a negative one names none (the
/// reader's "no drum"). A clip whose kit the song does not hold has rows that play no drum: their positions are dropped,
/// and it is reported.
pub fn drum_ids(doc: &mut Node, ctx: &mut Context) {
    let Some(song) = doc.get_mut("song") else {
        return;
    };
    let kits = song.get_mut("instruments").and_then(Node::entries_mut);
    let Some(kits) = kits else {
        return;
    };
    let mut next = kits
        .iter()
        .filter(|(kind, _)| kind == "kit")
        .flat_map(|(_, kit)| kit.get("soundSources").into_iter().flat_map(Node::entries))
        .filter_map(|(_, drum)| drum.get("id").and_then(Node::int))
        .max()
        .unwrap_or(0)
        + 1;
    for (kind, kit) in kits.iter_mut() {
        if kind != "kit" {
            continue;
        }
        for (_, drum) in kit
            .get_mut("soundSources")
            .and_then(Node::entries_mut)
            .into_iter()
            .flatten()
        {
            if drum.get("id").is_none() {
                drum.set("id", Node::Text(next.to_string()));
                next += 1;
            }
        }
    }
    // Each kit's drum ids in position order, by the names a clip finds its kit by
    let kits: Vec<(Node, Vec<String>)> = doc
        .get("song")
        .and_then(|s| s.get("instruments"))
        .into_iter()
        .flat_map(Node::entries)
        .filter(|(kind, _)| kind == "kit")
        .map(|(_, kit)| {
            let ids = kit
                .get("soundSources")
                .into_iter()
                .flat_map(Node::entries)
                .filter_map(|(_, drum)| drum.get("id").and_then(Node::text).map(str::to_string))
                .collect();
            (kit.clone(), ids)
        })
        .collect();
    let mut past_end: Vec<String> = Vec::new();
    let mut no_kit: Vec<String> = Vec::new();
    for_each_clip(doc, &mut |clip| {
        let reference = clip_ref(clip);
        let Some((_, ids)) = kits.iter().find(|(kit, _)| names(kit, &reference)) else {
            let mut had_positions = false;
            for (_, row) in clip
                .get_mut("noteRows")
                .and_then(Node::entries_mut)
                .into_iter()
                .flatten()
            {
                had_positions |= row.remove("drumIndex").is_some();
            }
            if had_positions {
                no_kit.push(
                    reference
                        .0
                        .clone()
                        .unwrap_or_else(|| "(unnamed)".to_string()),
                );
            }
            return;
        };
        let Some(rows) = clip.get_mut("noteRows").and_then(Node::entries_mut) else {
            return;
        };
        for (_, row) in rows.iter_mut() {
            let Some(index) = row.remove("drumIndex") else {
                continue;
            };
            let Some(position) = index.int().filter(|&i| i >= 0) else {
                continue; // no drum
            };
            let id = match usize::try_from(position).ok().and_then(|i| ids.get(i)) {
                Some(id) => id,
                None => {
                    past_end.push(index.text().unwrap_or("?").to_string());
                    let Some(first) = ids.first() else {
                        continue; // a kit with no drums: the row plays none
                    };
                    first
                }
            };
            row.set("drumId", Node::Text(id.clone()));
        }
    });
    for kit in no_kit {
        ctx.note(
            "drum ids",
            format!("a clip names kit {kit}, which the song does not hold: its rows play no drum"),
        );
    }
    for index in past_end {
        ctx.note(
            "drum ids",
            format!("a kit row's drumIndex {index} is past its kit's drums: it plays the first, as the firmware read it"),
        );
    }
}
