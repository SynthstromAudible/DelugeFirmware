//! A song saved with param layers (#5425's firmware: `earliestCompatibleFirmware` c1.4.0 or later) is converted by the
//! firmware's own reader, run as the host harness's `convert_layered` scenario, not by the passes. These tests stand a
//! script in for the harness: it copies the document it is given to the output, so a test sees what the upgrader
//! handed the reader.

use deluge_upgrade::tree::Node;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

fn fixture(name: &str) -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../../tests/fixtures/upstream_5425")
        .join(name)
}

/// A fresh scratch directory for test `name`.
fn scratch(name: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!(
        "deluge-upgrade-layered-{name}-{}",
        std::process::id()
    ));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

/// A stand-in harness in `dir`: as `convert_layered` it copies its input to its output and exits with `code`; as any
/// other scenario it fails.
fn harness(dir: &Path, code: i32) -> PathBuf {
    let path = dir.join("harness.sh");
    let script = format!(
        "#!/bin/sh\n\
         [ \"$GOLDEN_SCENARIO\" = convert_layered ] || exit 3\n\
         IFS=$(printf '\\037'); set -- $DRV_ARGS\n\
         if [ {code} -eq 0 ]; then cp \"$1\" \"$2\"; fi\n\
         echo \"DRV-EXIT code={code}\"\n"
    );
    std::fs::write(&path, script).unwrap();
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o755)).unwrap();
    }
    path
}

/// The upgrader run over `inputs` into `dir/out`, from `dir`, with `harness` passed when given and no
/// `DELUGE_HARNESS`.
fn upgrade(dir: &Path, inputs: &[&Path], harness: Option<&Path>) -> Output {
    let mut cmd = Command::new(env!("CARGO_BIN_EXE_deluge-upgrade"));
    cmd.current_dir(dir).env_remove("DELUGE_HARNESS");
    cmd.args(inputs).arg("--out").arg(dir.join("out"));
    if let Some(harness) = harness {
        cmd.arg("--harness").arg(harness);
    }
    cmd.output().unwrap()
}

fn copy_in(dir: &Path, name: &str) -> PathBuf {
    let path = dir.join(Path::new(name).file_name().unwrap());
    std::fs::copy(fixture(name), &path).unwrap();
    path
}

#[test]
fn converts_a_song_saved_with_param_layers_through_the_harness() {
    let dir = scratch("song");
    let song = copy_in(&dir, "SYNTH_LAYERED.XML");
    let run = upgrade(&dir, &[&song], Some(&harness(&dir, 0)));
    assert!(
        run.status.success(),
        "{}",
        String::from_utf8_lossy(&run.stderr)
    );
    // The reader was given the song as saved: its layered strings and its own stamp, no pass run over it
    let handed = std::fs::read_to_string(dir.join("out/SYNTH_LAYERED.json")).unwrap();
    assert!(handed.contains("presetPatchedParams"));
    let doc = Node::parse_xml(&handed).unwrap();
    let original = Node::parse_xml(&std::fs::read_to_string(&song).unwrap()).unwrap();
    assert_eq!(doc, original);
    assert!(String::from_utf8_lossy(&run.stderr).contains("CONVERTED"));
}

#[test]
fn gives_the_reader_a_layered_kit_with_its_rows_by_drum_id() {
    let dir = scratch("kit");
    let kit = copy_in(&dir, "KIT_LAYERED.XML");
    assert!(std::fs::read_to_string(&kit).unwrap().contains("drumIndex"));
    let run = upgrade(&dir, &[&kit], Some(&harness(&dir, 0)));
    assert!(
        run.status.success(),
        "{}",
        String::from_utf8_lossy(&run.stderr)
    );
    let handed = std::fs::read_to_string(dir.join("out/KIT_LAYERED.json")).unwrap();
    assert!(!handed.contains("drumIndex"));
    assert!(handed.contains("drumId"));
}

#[test]
fn refuses_a_layered_song_with_no_harness() {
    let dir = scratch("none");
    let song = copy_in(&dir, "SYNTH_LAYERED.XML");
    let run = upgrade(&dir, &[&song], None);
    assert!(!run.status.success());
    assert!(String::from_utf8_lossy(&run.stderr).contains(
        "saved with param layers (#5425): build the host harness or pass --harness to convert it"
    ));
    assert!(!dir.join("out/SYNTH_LAYERED.json").exists());
}

#[test]
fn writes_nothing_for_a_layered_song_the_reader_refuses() {
    let dir = scratch("refused");
    let song = copy_in(&dir, "SYNTH_LAYERED.XML");
    let run = upgrade(&dir, &[&song], Some(&harness(&dir, 12)));
    assert!(!run.status.success());
    assert!(String::from_utf8_lossy(&run.stderr).contains("code=12"));
    assert!(!dir.join("out/SYNTH_LAYERED.json").exists());
}

#[test]
fn upgrades_the_other_files_of_a_run_that_has_a_layered_one() {
    let dir = scratch("others");
    let song = copy_in(&dir, "SYNTH_LAYERED.XML");
    let legacy = dir.join("OLD.XML");
    std::fs::write(&legacy, "<sound firmwareVersion=\"4.1.4\" earliestCompatibleFirmware=\"4.1.0-alpha\" mode=\"subtractive\"/>\n")
        .unwrap();
    let run = upgrade(&dir, &[&song, &legacy], None);
    assert!(!run.status.success());
    assert!(dir.join("out/OLD.json").exists());
    assert!(!dir.join("out/SYNTH_LAYERED.json").exists());
}

#[test]
fn upgrades_a_layered_midi_preset_with_its_cc_values() {
    // #5425 stamps a preset as earlier firmware can read it: it goes through the passes, which keep its CC values
    let dir = scratch("midi");
    let preset = copy_in(&dir, "MIDI/MIDI_LAYERED.XML");
    let run = upgrade(&dir, &[&preset], None);
    assert!(
        run.status.success(),
        "{}",
        String::from_utf8_lossy(&run.stderr)
    );
    let json = std::fs::read_to_string(dir.join("out/MIDI_LAYERED.json")).unwrap();
    assert!(json.contains("\"presetMidiValues\""));
    assert!(json.contains("\"p1\": 536870912"));
}

#[test]
fn writes_a_document_back_as_xml_that_parses_to_the_same_tree() {
    for name in [
        "SYNTH_LAYERED.XML",
        "KIT_LAYERED.XML",
        "MIDI/MIDI_LAYERED.XML",
    ] {
        let doc = Node::parse_xml(&std::fs::read_to_string(fixture(name)).unwrap()).unwrap();
        assert_eq!(Node::parse_xml(&doc.to_xml()).unwrap(), doc, "{name}");
    }
}
