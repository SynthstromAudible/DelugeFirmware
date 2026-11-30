//! A kit clip row names its drum by the drum's id (`drumId`); the upgrader rewrites an old file's position
//! (`drumIndex`) as that id, giving the kit's drums ids where they have none.

use deluge_upgrade::passes::drum_ids::drum_ids;
use deluge_upgrade::report::Report;
use deluge_upgrade::tree::Node;
use deluge_upgrade::upgrade::Context;
use std::path::Path;

fn run(xml: &str) -> (Node, Report) {
    let mut doc = Node::parse_xml(xml).unwrap();
    let mut report = Report::default();
    drum_ids(
        &mut doc,
        &mut Context::new(Path::new("t.XML"), None, &mut report),
    );
    (doc, report)
}

fn drums(doc: &Node) -> Vec<Option<String>> {
    doc.get("song")
        .and_then(|s| s.get("instruments"))
        .into_iter()
        .flat_map(Node::entries)
        .filter(|(kind, _)| kind == "kit")
        .flat_map(|(_, kit)| kit.get("soundSources").into_iter().flat_map(Node::entries))
        .map(|(_, drum)| drum.get("id").and_then(Node::text).map(str::to_string))
        .collect()
}

fn rows(doc: &Node) -> Vec<(Option<String>, Option<String>)> {
    let clips = doc.get("song").and_then(|s| s.get("sessionClips")).unwrap();
    clips
        .entries()
        .iter()
        .flat_map(|(_, clip)| clip.get("noteRows").into_iter().flat_map(Node::entries))
        .map(|(_, row)| {
            let get = |k: &str| row.get(k).and_then(Node::text).map(str::to_string);
            (get("drumId"), get("drumIndex"))
        })
        .collect()
}

const KIT_SONG: &str = r#"<song>
  <instruments>
    <kit presetName="KIT1">
      <soundSources><sound name="A"/><sound name="B"/><sound name="C"/></soundSources>
    </kit>
  </instruments>
  <sessionClips>
    <instrumentClip instrumentPresetName="KIT1">
      <noteRows><noteRow drumIndex="2"/><noteRow drumIndex="0"/><noteRow/></noteRows>
    </instrumentClip>
  </sessionClips>
</song>"#;

#[test]
fn rows_name_their_drums_by_id_and_drums_without_ids_get_them() {
    let (doc, _) = run(KIT_SONG);
    let ids = drums(&doc);
    assert_eq!(ids.len(), 3);
    assert!(ids.iter().all(Option::is_some), "every drum has an id");
    let mut distinct = ids.clone();
    distinct.sort();
    distinct.dedup();
    assert_eq!(distinct.len(), 3, "the ids are distinct");
    assert_eq!(
        rows(&doc),
        vec![(ids[2].clone(), None), (ids[0].clone(), None), (None, None)]
    );
}

#[test]
fn drums_with_ids_keep_them_and_new_ones_go_above() {
    let (doc, _) = run(&KIT_SONG.replace(r#"<sound name="B"/>"#, r#"<sound name="B" id="40"/>"#));
    let ids = drums(&doc);
    assert_eq!(ids[1].as_deref(), Some("40"));
    for id in [&ids[0], &ids[2]] {
        assert!(id.as_deref().unwrap().parse::<u32>().unwrap() > 40);
    }
}

#[test]
fn an_index_past_the_drums_names_the_first_drum_as_the_old_reader_did_and_is_reported() {
    let (doc, report) = run(&KIT_SONG.replace(r#"drumIndex="2""#, r#"drumIndex="9""#));
    let ids = drums(&doc);
    assert_eq!(rows(&doc)[0], (ids[0].clone(), None));
    assert!(report.to_json().contains("drum ids"));
}

#[test]
fn a_gate_row_and_a_preset_are_left_alone() {
    let (doc, _) = run(&KIT_SONG.replace(r#"<noteRow/>"#, r#"<noteRow gateOutput="2"/>"#));
    let clips = doc.get("song").and_then(|s| s.get("sessionClips")).unwrap();
    let gate = clips.entries()[0].1.get("noteRows").unwrap().entries()[2]
        .1
        .clone();
    assert_eq!(gate.get("gateOutput").and_then(Node::text), Some("2"));
    assert!(gate.get("drumId").is_none());
    let (preset, _) = run(r#"<kit><soundSources><sound name="A"/></soundSources></kit>"#);
    assert_eq!(
        preset,
        Node::parse_xml(r#"<kit><soundSources><sound name="A"/></soundSources></kit>"#).unwrap()
    );
}

#[test]
fn a_negative_index_names_no_drum_as_the_old_reader_read_it() {
    let (doc, _) = run(&KIT_SONG.replace(r#"drumIndex="2""#, r#"drumIndex="-1""#));
    assert_eq!(rows(&doc)[0], (None, None));
}

#[test]
fn a_clip_whose_kit_the_song_lacks_plays_no_drum_and_is_reported() {
    let (doc, report) = run(&KIT_SONG.replace(
        r#"<instrumentClip instrumentPresetName="KIT1">"#,
        r#"<instrumentClip instrumentPresetName="KIT9">"#,
    ));
    assert_eq!(rows(&doc), vec![(None, None), (None, None), (None, None)]);
    assert!(report.to_json().contains("KIT9"));
}
