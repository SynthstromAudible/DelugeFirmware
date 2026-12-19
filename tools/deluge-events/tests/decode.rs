use deluge_events::elf::{build_elf, build_id_note};
use deluge_events::{Args, run};

fn stream() -> Vec<u8> {
    let mut s = Vec::new();
    // Heartbeat: version 1, id [1,2,3,4], 1000 Hz, ticks 0, drops 0.
    let mut hb = vec![0u8, 0, 1, 4, 1, 2, 3, 4];
    hb.extend_from_slice(&1000u32.to_le_bytes());
    hb.extend_from_slice(&0u64.to_le_bytes());
    hb.extend_from_slice(&0u32.to_le_bytes());
    s.push(hb.len() as u8);
    s.extend_from_slice(&hb);
    // Site 16 at Δt 500, argument u32 5.
    s.extend_from_slice(&[7, 16, 0xf4, 0x03, 5, 0, 0, 0]);
    // Text "ok\n" at Δt 0.
    s.extend_from_slice(&[6, 4, 0, 3, b'o', b'k', b'\n']);
    s
}

fn elf_file(dir: &std::path::Path) -> std::path::PathBuf {
    let mut sites = vec![0u8; 16];
    sites.extend_from_slice(&0x100u32.to_le_bytes());
    sites.extend_from_slice(&[1, 2, 1, 5, 4, 0, 0, 0, 3]);
    sites.extend_from_slice(b"audion={}");
    let note = build_id_note(&[1, 2, 3, 4]);
    let path = dir.join("image.elf");
    std::fs::write(
        &path,
        build_elf(&[
            (".note.gnu.build-id", 7, 2, 0x2000_0000, &note),
            (".deluge.sites", 1, 0, 0, &sites),
        ]),
    )
    .unwrap();
    path
}

fn decoded(args: &Args) -> (String, String) {
    let (mut out, mut err) = (Vec::new(), Vec::new());
    assert_eq!(run(args, &stream()[..], &mut out, &mut err), 0);
    (
        String::from_utf8(out).unwrap(),
        String::from_utf8(err).unwrap(),
    )
}

#[test]
fn a_stream_decodes_against_its_elf() {
    let dir = std::env::temp_dir().join(format!("deluge-events-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let elf = elf_file(&dir);
    let (out, err) = decoded(&Args {
        elf: Some(elf),
        ..Args::default()
    });
    assert_eq!(out, "0.500000 INFO  [audio] n=5\nok\n");
    assert_eq!(err, "");
    let (out, _) = decoded(&Args {
        elf_dirs: vec![dir.clone()],
        ..Args::default()
    });
    assert_eq!(out, "0.500000 INFO  [audio] n=5\nok\n");
    std::fs::remove_dir_all(&dir).unwrap();
}
