//! The settings pass: a card's MIDIDevices.XML and MIDIFollow.XML converted to SETTINGS/MIDI as the firmware's
//! old readers read them (tests/fixtures/midi-settings).

use deluge_upgrade::documents;
use deluge_upgrade::settings::json::{self, Value};
use deluge_upgrade::settings::{Reference, clean, convert_settings};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};

const FIXTURES: &str = "../../tests/fixtures/midi-settings";

/// A fresh card directory with `SETTINGS/` made, removed when dropped.
struct Card {
    root: PathBuf,
}

impl Card {
    fn new() -> Card {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let root = std::env::temp_dir().join(format!(
            "deluge-upgrade-settings-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("SETTINGS")).unwrap();
        Card { root }
    }

    /// The card with `fixture` (relative to the fixtures) at `at` (relative to the card root).
    fn with(self, fixture: &str, at: &str) -> Card {
        std::fs::copy(Path::new(FIXTURES).join(fixture), self.root.join(at)).unwrap();
        self
    }

    fn convert(&self) -> Vec<PathBuf> {
        convert_settings(&self.root, Reference::bundled())
            .unwrap()
            .written
    }

    fn midi(&self, path: &str) -> PathBuf {
        self.root.join("SETTINGS/MIDI").join(path)
    }

    /// The body of the settings document at `path` under SETTINGS/MIDI.
    fn body(&self, path: &str, kind: &str) -> Value {
        let text = std::fs::read_to_string(self.midi(path)).unwrap();
        let document = json::parse(&text).unwrap();
        assert_eq!(
            document
                .get("deluge")
                .and_then(|h| h.get("kind"))
                .and_then(Value::as_str),
            Some(kind)
        );
        document.get(kind).cloned().unwrap()
    }

    /// The labels of the device files written, sorted.
    fn device_labels(&self) -> Vec<String> {
        let mut labels: Vec<String> = std::fs::read_dir(self.midi("Devices"))
            .map(|dir| {
                dir.filter_map(|e| e.ok())
                    .filter_map(|e| e.file_name().to_str().map(str::to_string))
                    .filter_map(|n| n.strip_suffix(".json").map(str::to_string))
                    .collect()
            })
            .unwrap_or_default();
        labels.sort();
        labels
    }
}

impl Drop for Card {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.root);
    }
}

fn json_of(text: &str) -> Value {
    json::parse(text).unwrap()
}

/// The device file body the firmware's codec reads: the reference's factory connection and zones, changed by `edit`.
fn device(device: &str, connection: &str, zones: &str) -> Value {
    json_of(&format!(
        r#"{{"device": {device}, "connection": {connection}, "zones": {zones}, "mappings": []}}"#
    ))
}

const NO_ZONES: &str = r#"{"in": {"lowerMembers": 0, "upperMembers": 0}, "out": {"lowerMembers": 0, "upperMembers": 0}}"#;
const MPE_ZONES: &str = r#"{"in": {"lowerMembers": 7, "upperMembers": 7}, "out": {"lowerMembers": 7, "upperMembers": 7}}"#;

fn connection(send: bool, receive: bool, thru: bool, relative: bool, velocity: i64) -> String {
    format!(
        r#"{{"sendClock": {send}, "receiveClock": {receive}, "thru": {thru}, "relative": {relative}, "velocityToLevel": {velocity}}}"#
    )
}

#[test]
fn din_fixture_converts_to_its_devices_file() {
    let card = Card::new().with("devices/din.XML", "SETTINGS/MIDIDevices.XML");
    card.convert();
    // The MPE port's entry is its factory settings: no file
    assert_eq!(card.device_labels(), vec!["DIN"]);
    assert_eq!(
        card.body("Devices/DIN.json", "midiDevice"),
        device(
            r#"{"kind": "din"}"#,
            &connection(true, false, true, false, 0),
            NO_ZONES
        )
    );
}

#[test]
fn hosted_fixture_converts_to_its_devices_files() {
    let card = Card::new().with("devices/hosted.XML", "SETTINGS/MIDIDevices.XML");
    card.convert();
    assert_eq!(
        card.device_labels(),
        vec!["LPK25", "SQ-1 port 1", "SQ-1 port 2"]
    );
    // Saved before ports were told apart: any port of the device
    assert_eq!(
        card.body("Devices/LPK25.json", "midiDevice"),
        device(
            r#"{"kind": "usbDownstream", "name": "LPK25", "vendorId": "0x09e8", "productId": "0x0076", "port": null}"#,
            &connection(true, true, true, true, 0),
            NO_ZONES
        )
    );
    assert_eq!(
        card.body("Devices/SQ-1 port 2.json", "midiDevice"),
        device(
            r#"{"kind": "usbDownstream", "name": "SQ-1", "vendorId": "0x1c75", "productId": "0x0288", "port": 2}"#,
            &connection(true, false, false, false, 0),
            r#"{"in": {"lowerMembers": 0, "upperMembers": 7}, "out": {"lowerMembers": 0, "upperMembers": 0}}"#
        )
    );
}

#[test]
fn usb_zones_fixture_converts_to_its_devices_files() {
    let card = Card::new().with("devices/usb_zones.XML", "SETTINGS/MIDIDevices.XML");
    card.convert();
    assert_eq!(card.device_labels(), vec!["USB MIDI", "USB MPE"]);
    assert_eq!(
        card.body("Devices/USB MIDI.json", "midiDevice"),
        device(
            r#"{"kind": "usbUpstream", "port": 1}"#,
            &connection(true, true, false, false, 0),
            r#"{"in": {"lowerMembers": 15, "upperMembers": 0}, "out": {"lowerMembers": 15, "upperMembers": 0}}"#
        )
    );
    // The MPE port's factory zones were set when the file was read, so the file's are not applied
    assert_eq!(
        card.body("Devices/USB MPE.json", "midiDevice"),
        device(
            r#"{"kind": "usbUpstream", "port": 2}"#,
            &connection(false, true, false, true, 64),
            MPE_ZONES
        )
    );
}

#[test]
fn all_fixture_converts_every_configured_device() {
    let card = Card::new().with("devices/all.XML", "SETTINGS/MIDIDevices.XML");
    card.convert();
    assert_eq!(
        card.device_labels(),
        vec!["DIN", "SQ-1 port 1", "SQ-1 port 2", "USB MIDI", "USB MPE"]
    );
}

#[test]
fn the_card_root_midi_devices_xml_converts_like_settings() {
    let card = Card::new().with("devices/din.XML", "MIDIDevices.XML");
    card.convert();
    assert_eq!(card.device_labels(), vec!["DIN"]);
    // The SETTINGS one wins where both are (the firmware read it first)
    let both = Card::new()
        .with("devices/din.XML", "MIDIDevices.XML")
        .with("devices/usb_zones.XML", "SETTINGS/MIDIDevices.XML");
    both.convert();
    assert_eq!(both.device_labels(), vec!["USB MIDI", "USB MPE"]);
}

/// The reference's param target for a follow-file tag in a scope.
fn param(tag: &str, scope: &str) -> Value {
    Reference::bundled().param(tag, scope).unwrap()
}

/// The CCs (or None for an unbound binding) `bindings` give `target`, in order.
fn ccs_of(bindings: &Value, target: &Value) -> Vec<Option<i64>> {
    bindings
        .get("bindings")
        .unwrap()
        .items()
        .iter()
        .filter(|b| b.get("target") == Some(target))
        .map(|b| {
            b.get("control")
                .and_then(|c| c.get("number"))
                .and_then(Value::as_int)
        })
        .collect()
}

#[test]
fn defaults_fixture_converts_what_the_old_reader_made_of_a_default_file() {
    let card = Card::new().with("follow/defaults.XML", "SETTINGS/MIDIFollow.XML");
    card.convert();
    let follow = card.body("Follow.json", "midiFollow");
    let mut expected = Reference::bundled().follow_defaults().clone();
    expected.set("flashImported", Value::Bool(false));
    let mut channels = expected.get("channels").cloned().unwrap();
    channels.set("a", json_of(r#"{"channel": 1, "device": null}"#));
    expected.set("channels", channels);
    expected.set("mappings", json_of(r#"["Converted"]"#));
    assert_eq!(follow, expected);
    // The old reader put an arp tag (and the compressor threshold's) on the song's param as well as the sound's, so a
    // card's default file followed song-wide CCs the factory map does not: those, and only those, are converted
    let converted = card.body("Mappings/Converted.json", "midiMappings");
    let bindings = converted.get("bindings").unwrap().items();
    assert_eq!(bindings.len(), 16);
    assert!(
        bindings
            .iter()
            .all(|b| b.get("target").and_then(|t| t.get("scope")) == Some(&Value::str("global")))
    );
    assert_eq!(
        ccs_of(&converted, &param("arpGate", "global")),
        vec![Some(50)]
    );
    assert_eq!(
        ccs_of(&converted, &param("compressorThreshold", "global")),
        vec![Some(27)]
    );
}

#[test]
fn no_follow_file_writes_the_default_follow_json_and_no_converted_map() {
    let card = Card::new().with("devices/din.XML", "SETTINGS/MIDIDevices.XML");
    card.convert();
    let mut expected = Reference::bundled().follow_defaults().clone();
    expected.set("flashImported", Value::Bool(false));
    assert_eq!(card.body("Follow.json", "midiFollow"), expected);
    assert!(!card.midi("Mappings/Converted.json").exists());
}

#[test]
fn custom_mappings_fixture_holds_only_its_differences_from_the_factory_map() {
    let card = Card::new().with("follow/custom_mappings.XML", "SETTINGS/MIDIFollow.XML");
    card.convert();
    let follow = card.body("Follow.json", "midiFollow");
    assert_eq!(follow.get("mappings"), Some(&json_of(r#"["Converted"]"#)));
    let converted = card.body("Mappings/Converted.json", "midiMappings");
    // Pan on two CCs; the arp gate and the LPF moved; the stutter rate's CC the LPF's now; no reverb
    assert_eq!(
        ccs_of(&converted, &param("pan", "sound")),
        vec![Some(10), Some(11)]
    );
    assert_eq!(
        ccs_of(&converted, &param("arpGate", "sound")),
        vec![Some(64)]
    );
    assert_eq!(
        ccs_of(&converted, &param("arpGate", "global")),
        vec![Some(64)]
    );
    assert_eq!(
        ccs_of(&converted, &param("lpfFrequency", "sound")),
        vec![Some(20)]
    );
    assert_eq!(
        ccs_of(&converted, &param("stutterRate", "sound")),
        vec![Some(20)]
    );
    assert_eq!(
        ccs_of(&converted, &param("reverbAmount", "global")),
        vec![None]
    );
    // A param the file maps as the factory does is not in it
    assert_eq!(ccs_of(&converted, &param("portamento", "sound")), vec![]);
    // The stutter rate is written before the LPF, so CC 20 moves the LPF, as the old reader left it
    let bindings = converted.get("bindings").unwrap().items();
    let at = |target: &Value| {
        bindings
            .iter()
            .position(|b| b.get("target") == Some(target))
    };
    assert!(at(&param("stutterRate", "sound")) < at(&param("lpfFrequency", "sound")));
}

#[test]
fn channels_fixture_converts_its_follow_settings() {
    let card = Card::new().with("follow/channels.XML", "SETTINGS/MIDIFollow.XML");
    card.convert();
    let follow = card.body("Follow.json", "midiFollow");
    let channels = follow.get("channels").unwrap();
    assert_eq!(
        channels.get("a"),
        Some(&json_of(r#"{"channel": 1, "device": {"kind": "din"}}"#))
    );
    assert_eq!(
        channels.get("b"),
        Some(&json_of(r#"{"channel": 16, "device": null}"#))
    );
    assert_eq!(
        channels.get("c"),
        Some(&json_of(r#"{"channel": "lowerZone", "device": null}"#))
    );
    assert_eq!(
        channels.get("track1"),
        Some(&json_of(
            r#"{"channel": 3, "device": {"kind": "usbDownstream", "name": "SQ-1", "vendorId": "0x1c75", "productId": "0x0288", "port": 2}}"#
        ))
    );
    assert_eq!(
        channels.get("track2"),
        Some(&json_of(
            r#"{"channel": 5, "device": {"kind": "usbUpstream", "port": 2}}"#
        ))
    );
    assert_eq!(channels.get("track3"), Some(&Value::Null));
    assert_eq!(follow.get("kitRootNote"), Some(&Value::Int(48)));
    assert_eq!(
        follow.get("feedback"),
        Some(&json_of(
            r#"{"channel": "trackAndB", "automation": "medium", "filter": true}"#
        ))
    );
    assert_eq!(follow.get("displayParamPopup"), Some(&Value::Bool(true)));
    assert_eq!(follow.get("flashImported"), Some(&Value::Bool(false)));
    assert_eq!(follow.get("mappings"), Some(&json_of(r#"["Converted"]"#)));
}

#[test]
fn the_upper_zone_reads_back() {
    // The old writer wrote the upper zone as 18, which its reader refused: the follow channel was lost
    let card = Card::new().with("follow/upper_zone.XML", "SETTINGS/MIDIFollow.XML");
    card.convert();
    let follow = card.body("Follow.json", "midiFollow");
    assert_eq!(
        follow.get("channels").and_then(|c| c.get("a")),
        Some(&json_of(r#"{"channel": "upperZone", "device": null}"#))
    );
}

#[test]
fn the_xml_is_untouched() {
    let card = Card::new()
        .with("devices/all.XML", "SETTINGS/MIDIDevices.XML")
        .with("follow/custom_mappings.XML", "SETTINGS/MIDIFollow.XML");
    card.convert();
    for (written, fixture) in [
        ("SETTINGS/MIDIDevices.XML", "devices/all.XML"),
        ("SETTINGS/MIDIFollow.XML", "follow/custom_mappings.XML"),
    ] {
        assert_eq!(
            std::fs::read(card.root.join(written)).unwrap(),
            std::fs::read(Path::new(FIXTURES).join(fixture)).unwrap()
        );
    }
}

#[test]
fn settings_xml_never_reaches_the_song_passes() {
    let card = Card::new()
        .with("devices/all.XML", "SETTINGS/MIDIDevices.XML")
        .with("follow/defaults.XML", "SETTINGS/MIDIFollow.XML")
        .with("devices/din.XML", "MIDIDevices.XML");
    std::fs::create_dir_all(card.root.join("SONGS")).unwrap();
    std::fs::write(card.root.join("SONGS/SONG001.XML"), "<song/>").unwrap();
    let found: Vec<PathBuf> = documents(&card.root)
        .unwrap()
        .into_iter()
        .map(|(_, relative)| relative)
        .collect();
    assert_eq!(found, vec![PathBuf::from("SONGS/SONG001.XML")]);
}

#[test]
fn a_clean_document_names_its_kind_schema_and_the_upgrader() {
    let text = clean::document("midiFollow", 10, json_of(r#"{"kitRootNote": 36}"#));
    let document = json_of(&text);
    assert_eq!(
        document.get("deluge"),
        Some(&json_of(&format!(
            r#"{{"kind": "midiFollow", "schema": 10, "firmware": "deluge-upgrade {}"}}"#,
            env!("CARGO_PKG_VERSION")
        )))
    );
    assert_eq!(
        document.get("midiFollow"),
        Some(&json_of(r#"{"kitRootNote": 36}"#))
    );
}

/// Writes `text` at `path` under the card's SETTINGS/MIDI.
fn put(card: &Card, path: &str, text: &str) {
    let at = card.midi(path);
    std::fs::create_dir_all(at.parent().unwrap()).unwrap();
    std::fs::write(at, text).unwrap();
}

#[test]
fn an_existing_device_file_keeps_its_stack_and_takes_the_xml_where_it_holds_defaults() {
    let card = Card::new().with("devices/din.XML", "SETTINGS/MIDIDevices.XML");
    // Learned since the new firmware booted: a stack, and relative on (the XML has it off); thru at its default
    put(
        &card,
        "Devices/My DIN.json",
        &clean::document(
            "midiDevice",
            10,
            device(
                r#"{"kind": "din"}"#,
                &connection(true, true, false, true, 0),
                NO_ZONES,
            ),
        )
        .replace(r#""mappings": []"#, r#""mappings": ["Learned DIN"]"#),
    );
    card.convert();
    assert_eq!(card.device_labels(), vec!["My DIN"]);
    let mut expected = device(
        r#"{"kind": "din"}"#,
        &connection(true, false, true, true, 0),
        NO_ZONES,
    );
    expected.set("mappings", json_of(r#"["Learned DIN"]"#));
    assert_eq!(card.body("Devices/My DIN.json", "midiDevice"), expected);
}

#[test]
fn a_new_device_file_takes_a_label_the_card_has_not() {
    let card = Card::new().with("devices/hosted.XML", "SETTINGS/MIDIDevices.XML");
    // Another device's file already holds the label the XML's LPK25 would take
    put(
        &card,
        "Devices/LPK25.json",
        &clean::document(
            "midiDevice",
            10,
            device(
                r#"{"kind": "usbDownstream", "name": "LPK25", "vendorId": "0x09e8", "productId": "0x0077", "port": null}"#,
                &connection(false, true, false, false, 0),
                NO_ZONES,
            ),
        ),
    );
    card.convert();
    assert_eq!(
        card.device_labels(),
        vec!["LPK25", "LPK25 (2)", "SQ-1 port 1", "SQ-1 port 2"]
    );
}

#[test]
fn converted_goes_under_the_maps_already_in_the_default_stack() {
    let card = Card::new().with("follow/custom_mappings.XML", "SETTINGS/MIDIFollow.XML");
    let mut existing = Reference::bundled().follow_defaults().clone();
    existing.set("mappings", json_of(r#"["Commands", "Learned"]"#));
    put(
        &card,
        "Follow.json",
        &clean::document("midiFollow", 10, existing),
    );
    card.convert();
    assert_eq!(
        card.body("Follow.json", "midiFollow").get("mappings"),
        Some(&json_of(r#"["Converted", "Commands", "Learned"]"#))
    );
}

#[test]
fn follow_json_takes_the_xml_only_where_it_holds_defaults_and_keeps_both_flags() {
    let card = Card::new().with("follow/channels.XML", "SETTINGS/MIDIFollow.XML");
    let mut existing = Reference::bundled().follow_defaults().clone();
    let mut channels = existing.get("channels").cloned().unwrap();
    channels.set("b", json_of(r#"{"channel": 9, "device": null}"#));
    existing.set("channels", channels);
    existing.set("kitRootNote", Value::Int(40));
    existing.set(
        "feedback",
        json_of(r#"{"channel": "none", "automation": "high", "filter": false}"#),
    );
    existing.set("flashImported", Value::Bool(true));
    existing.set("legacyNoticeShown", Value::Bool(true));
    put(
        &card,
        "Follow.json",
        &clean::document("midiFollow", 10, existing),
    );
    card.convert();
    let follow = card.body("Follow.json", "midiFollow");
    let channels = follow.get("channels").unwrap();
    assert_eq!(
        channels.get("a"),
        Some(&json_of(r#"{"channel": 1, "device": {"kind": "din"}}"#)),
        "unset: the XML's"
    );
    assert_eq!(
        channels.get("b"),
        Some(&json_of(r#"{"channel": 9, "device": null}"#)),
        "set since: kept"
    );
    assert_eq!(follow.get("kitRootNote"), Some(&Value::Int(40)));
    assert_eq!(
        follow.get("feedback"),
        Some(&json_of(
            r#"{"channel": "trackAndB", "automation": "high", "filter": true}"#
        ))
    );
    assert_eq!(follow.get("displayParamPopup"), Some(&Value::Bool(true)));
    assert_eq!(follow.get("flashImported"), Some(&Value::Bool(true)));
    assert_eq!(follow.get("legacyNoticeShown"), Some(&Value::Bool(true)));
}

#[test]
fn a_second_run_changes_nothing() {
    let card = Card::new()
        .with("devices/all.XML", "SETTINGS/MIDIDevices.XML")
        .with("follow/custom_mappings.XML", "SETTINGS/MIDIFollow.XML");
    let first = card.convert();
    assert!(!first.is_empty());
    let before: Vec<(PathBuf, Vec<u8>)> = first
        .iter()
        .map(|p| (p.clone(), std::fs::read(p).unwrap()))
        .collect();
    assert_eq!(card.convert(), Vec::<PathBuf>::new(), "nothing written");
    for (path, bytes) in before {
        assert_eq!(std::fs::read(&path).unwrap(), bytes);
    }
}

#[test]
fn a_second_run_after_a_reset_changes_nothing() {
    let card = Card::new().with("follow/channels.XML", "SETTINGS/MIDIFollow.XML");
    card.convert();
    // Reset MIDI Follow on the Deluge since: Follow.json back to its defaults
    let reset = clean::document(
        "midiFollow",
        10,
        Reference::bundled().follow_defaults().clone(),
    );
    put(&card, "Follow.json", &reset);
    assert_eq!(card.convert(), Vec::<PathBuf>::new());
    assert_eq!(
        std::fs::read_to_string(card.midi("Follow.json")).unwrap(),
        reset
    );
}

#[test]
fn an_unparseable_follow_json_is_not_written_over() {
    let card = Card::new().with("follow/channels.XML", "SETTINGS/MIDIFollow.XML");
    put(&card, "Follow.json", "{ not json");
    card.convert();
    assert_eq!(
        std::fs::read_to_string(card.midi("Follow.json")).unwrap(),
        "{ not json"
    );
}

#[test]
fn an_unparseable_device_file_keeps_its_file_and_its_label() {
    let card = Card::new().with("devices/din.XML", "SETTINGS/MIDIDevices.XML");
    put(&card, "Devices/DIN.json", "{ not json");
    card.convert();
    assert_eq!(
        std::fs::read_to_string(card.midi("Devices/DIN.json")).unwrap(),
        "{ not json"
    );
    assert_eq!(card.device_labels(), vec!["DIN", "DIN (2)"]);
}

#[test]
fn a_converted_map_already_on_the_card_is_kept() {
    let card = Card::new().with("follow/custom_mappings.XML", "SETTINGS/MIDIFollow.XML");
    let held = clean::document("midiMappings", 10, json_of(r#"{"bindings": []}"#));
    put(&card, "Mappings/Converted.json", &held);
    card.convert();
    assert_eq!(
        std::fs::read_to_string(card.midi("Mappings/Converted.json")).unwrap(),
        held
    );
}

#[test]
fn a_lone_follow_temp_file_is_what_the_card_holds() {
    let card = Card::new().with("follow/channels.XML", "SETTINGS/MIDIFollow.XML");
    // A power cut mid-swap left only the temp file, which the firmware loads in Follow.json's place
    let mut held = Reference::bundled().follow_defaults().clone();
    held.set("kitRootNote", Value::Int(40));
    put(
        &card,
        "Follow.json.tmp",
        &clean::document("midiFollow", 10, held),
    );
    card.convert();
    assert_eq!(
        card.body("Follow.json", "midiFollow").get("kitRootNote"),
        Some(&Value::Int(40))
    );
    assert!(
        !card.midi("Follow.json.tmp").exists(),
        "merged, then removed"
    );
}

#[test]
fn a_device_name_ending_in_a_dot_labels_its_file_as_the_firmware_does() {
    let card = Card::new();
    let xml = std::fs::read_to_string(Path::new(FIXTURES).join("devices/hosted.XML"))
        .unwrap()
        .replace(r#"name="LPK25""#, r#"name="LPK25.""#);
    std::fs::write(card.root.join("SETTINGS/MIDIDevices.XML"), xml).unwrap();
    card.convert();
    assert!(card.device_labels().iter().any(|l| l == "LPK25_"));
}
