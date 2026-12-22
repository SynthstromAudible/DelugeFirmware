use deluge_events::elf::{build_elf, build_id_note};
use deluge_events::{Args, find_by_build_id, run};

/// A heartbeat frame naming build id @p id: 1000 Hz, ticks 0, drops 0.
fn heartbeat(id: [u8; 4]) -> Vec<u8> {
    let mut hb = vec![0u8, 0, 1, 4];
    hb.extend_from_slice(&id);
    hb.extend_from_slice(&1000u32.to_le_bytes());
    hb.extend_from_slice(&0u64.to_le_bytes());
    hb.extend_from_slice(&0u32.to_le_bytes());
    let mut f = vec![hb.len() as u8];
    f.extend_from_slice(&hb);
    f
}

fn stream() -> Vec<u8> {
    let mut s = heartbeat([1, 2, 3, 4]);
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
    // The channel records: `audio`'s (its sites name it) and one no site names.
    let mut channels = Vec::new();
    for hash in [0xe061_3999_u32, 0x1234_5678] {
        channels.extend_from_slice(&hash.to_le_bytes());
        channels.extend_from_slice(&0x2000_1000u32.to_le_bytes());
    }
    let path = dir.join("image.elf");
    std::fs::write(
        &path,
        build_elf(&[
            (".note.gnu.build-id", 7, 2, 0x2000_0000, &note),
            (".deluge.sites", 1, 0, 0, &sites),
            (".deluge.channels", 1, 2, 0x2000_0100, &channels),
        ]),
    )
    .unwrap();
    path
}

fn decoded(args: &Args) -> (String, String) {
    decoded_from(args, &stream()[..])
}

fn decoded_from(args: &Args, input: impl std::io::Read) -> (String, String) {
    let (mut out, mut err) = (Vec::new(), Vec::new());
    assert_eq!(run(args, input, &mut out, &mut err), 0);
    (
        String::from_utf8(out).unwrap(),
        String::from_utf8(err).unwrap(),
    )
}

/// A scratch directory holding the test ELF, removed when dropped.
struct Scratch(std::path::PathBuf);

impl Scratch {
    fn new(name: &str) -> Self {
        let dir = std::env::temp_dir().join(format!("deluge-events-{name}-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        Self(dir)
    }

    fn args(&self) -> Args {
        Args {
            elf: Some(elf_file(&self.0)),
            ..Args::default()
        }
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// A reader that gives one byte per read.
struct Trickle<'a>(&'a [u8]);

impl std::io::Read for Trickle<'_> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        let Some((&b, rest)) = self.0.split_first() else {
            return Ok(0);
        };
        buf[0] = b;
        self.0 = rest;
        Ok(1)
    }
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

#[test]
fn a_stream_from_another_image_is_named_each_time_it_changes() {
    let scratch = Scratch::new("other");
    // Another image, the ELF's, then another again.
    let mut bytes = heartbeat([9, 9, 9, 9]);
    bytes.extend(stream());
    bytes.extend(heartbeat([9, 9, 9, 9]));
    let (_, err) = decoded_from(&scratch.args(), &bytes[..]);
    let warning = "deluge-events: the stream's build id 09090909 is not the ELF's 01020304\n";
    assert_eq!(err, warning.repeat(2));
}

#[test]
fn drops_and_garbage_are_reported_and_the_stream_read_on() {
    let scratch = Scratch::new("drops");
    let mut bytes = b"SEGGER".to_vec();
    bytes.extend(stream());
    // Two dropped, no text among them.
    bytes.extend_from_slice(&[7, 1, 0, 2, 0, 0, 0, 0]);
    for _ in 0..60 {
        bytes.extend_from_slice(&[6, 4, 0, 3, b'o', b'k', b'\n']);
    }
    let (out, err) = decoded_from(&scratch.args(), &bytes[..]);
    assert!(
        err.contains("bytes passed over to find the next whole frame"),
        "{err}"
    );
    assert!(err.contains("2 frames dropped"), "{err}");
    assert!(out.ends_with("ok\nok\n"), "{out}");
}

#[test]
fn a_stream_read_a_byte_at_a_time_decodes_the_same() {
    let scratch = Scratch::new("trickle");
    let bytes = stream();
    assert_eq!(
        decoded_from(&scratch.args(), Trickle(&bytes)),
        decoded_from(&scratch.args(), &bytes[..])
    );
}

#[test]
fn text_needs_no_elf_and_prints_before_the_first_heartbeat() {
    let mut bytes = vec![6, 4, 0, 3, b'h', b'i', b'\n'];
    bytes.extend(heartbeat([7, 7, 7, 7]));
    let (out, err) = decoded_from(&Args::default(), &bytes[..]);
    assert_eq!(out, "hi\n");
    assert_eq!(err, "deluge-events: no ELF with build id 07070707 found\n");
}

#[test]
fn a_closed_output_ends_the_run() {
    struct Closed;
    impl std::io::Write for Closed {
        fn write(&mut self, _: &[u8]) -> std::io::Result<usize> {
            Err(std::io::ErrorKind::BrokenPipe.into())
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Err(std::io::ErrorKind::BrokenPipe.into())
        }
    }
    let scratch = Scratch::new("closed");
    let mut err = Vec::new();
    assert_eq!(run(&scratch.args(), &stream()[..], Closed, &mut err), 0);
}

#[test]
fn json_carries_each_events_display_line() {
    let scratch = Scratch::new("json-display");
    let args = Args {
        json: true,
        ..scratch.args()
    };
    let (out, _) = decoded(&args);
    let site = out.lines().find(|l| l.contains(r#""kind":"log""#)).unwrap();
    assert!(
        site.ends_with(r#","display":"0.500000 INFO  [audio] n=5"}"#),
        "{site}"
    );
    let text = out
        .lines()
        .find(|l| l.contains(r#""kind":"text""#))
        .unwrap();
    assert!(text.ends_with(r#","display":"ok"}"#), "{text}");
}

#[test]
fn an_elf_named_by_its_build_id_is_found_and_a_misnamed_one_is_not() {
    let scratch = Scratch::new("archive");
    let elf = elf_file(&scratch.0);
    let named = scratch.0.join("01020304.elf");
    std::fs::rename(&elf, &named).unwrap();
    assert_eq!(
        find_by_build_id(std::slice::from_ref(&scratch.0), &[1, 2, 3, 4]),
        Some(named.clone())
    );
    // A file named for another id is passed over for the scan's find.
    let wrong = scratch.0.join("05060708.elf");
    std::fs::rename(&named, &wrong).unwrap();
    assert_eq!(
        find_by_build_id(std::slice::from_ref(&scratch.0), &[5, 6, 7, 8]),
        None
    );
    assert_eq!(
        find_by_build_id(std::slice::from_ref(&scratch.0), &[1, 2, 3, 4]),
        Some(wrong)
    );
}

#[test]
fn channels_lists_each_channel_with_its_hash() {
    let scratch = Scratch::new("channels");
    let args = Args {
        channels: true,
        ..scratch.args()
    };
    let (out, _) = decoded_from(&args, &[][..]);
    assert_eq!(out, "e0613999 audio\n1d3fbde7 rust\n12345678 (unnamed)\n");
}

/// The test ELF with a contract site beside the log site: id 40, `E380 voice {} gone` with one u32.
fn contract_elf(dir: &std::path::Path) -> std::path::PathBuf {
    let mut sites = vec![0u8; 16];
    sites.extend_from_slice(&0x100u32.to_le_bytes());
    sites.extend_from_slice(&[1, 2, 1, 5, 4, 0, 0, 0, 3]);
    sites.extend_from_slice(b"audion={}");
    sites.resize(40, 0);
    let format = b"E380 voice {} gone";
    sites.extend_from_slice(&0x200u32.to_le_bytes());
    sites.extend_from_slice(&[2, 4, 1, 8, format.len() as u8, 0, 0, 0, 3]);
    sites.extend_from_slice(b"contract");
    sites.extend_from_slice(format);
    let note = build_id_note(&[1, 2, 3, 4]);
    let path = dir.join("contract.elf");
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

/// A heartbeat, then the contract site's frame with argument 7.
fn contract_stream() -> Vec<u8> {
    let mut s = heartbeat([1, 2, 3, 4]);
    s.extend_from_slice(&[7, 40, 0xf4, 0x03, 7, 0, 0, 0]);
    s
}

#[test]
fn a_contract_site_renders_as_a_contract_event() {
    let scratch = Scratch::new("contract");
    let elf = contract_elf(&scratch.0);
    let (out, _) = decoded_from(
        &Args {
            elf: Some(elf.clone()),
            ..Args::default()
        },
        &contract_stream()[..],
    );
    assert_eq!(out, "0.500000 CONTRACT E380 voice 7 gone\n");
    let (out, _) = decoded_from(
        &Args {
            elf: Some(elf),
            json: true,
            ..Args::default()
        },
        &contract_stream()[..],
    );
    let line = out.lines().find(|l| l.contains(r#""site":40"#)).unwrap();
    assert!(line.contains(r#""kind":"contract""#), "{line}");
    assert!(line.contains(r#""event":"CONTRACT""#), "{line}");
    assert!(
        line.ends_with(r#","display":"0.500000 CONTRACT E380 voice 7 gone"}"#),
        "{line}"
    );
}

#[test]
fn site_names_a_record_by_its_hex_id_and_refuses_an_unknown_one() {
    let scratch = Scratch::new("site");
    let elf = contract_elf(&scratch.0);
    let args = Args {
        elf: Some(elf.clone()),
        site: Some("0x28".into()),
        ..Args::default()
    };
    let (out, _) = decoded_from(&args, &[][..]);
    assert_eq!(out, "0x28 contract contract error - E380 voice {} gone\n");
    let args = Args {
        elf: Some(elf.clone()),
        site: Some("28".into()),
        ..Args::default()
    };
    let (bare, _) = decoded_from(&args, &[][..]);
    assert_eq!(
        bare, out,
        "an id as the halt screen shows it, without 0x, is the same id"
    );
    let args = Args {
        elf: Some(elf),
        site: Some("2c".into()),
        ..Args::default()
    };
    let (mut out, mut err) = (Vec::new(), Vec::new());
    assert_eq!(run(&args, &[][..], &mut out, &mut err), 2);
    assert!(
        String::from_utf8(err).unwrap().contains("no site 0x2c in"),
        "the error names the id"
    );
}

#[test]
fn a_contract_site_is_not_a_channel() {
    let scratch = Scratch::new("contract-channels");
    let args = Args {
        elf: Some(contract_elf(&scratch.0)),
        channels: true,
        ..Args::default()
    };
    let (out, _) = decoded_from(&args, &[][..]);
    assert_eq!(out, "e0613999 audio\n1d3fbde7 rust\n");
}

/// The contract stream, then a backtrace of two PCs: `[flags 0][count 2][pc u32 LE × 2]`.
fn contract_and_backtrace_stream() -> Vec<u8> {
    let mut s = contract_stream();
    s.extend_from_slice(&[12, 5, 0, 0, 2]);
    s.extend_from_slice(&0x2001_0004u32.to_le_bytes());
    s.extend_from_slice(&0x2002_0010u32.to_le_bytes());
    s
}

#[test]
fn a_violation_is_followed_by_its_backtrace() {
    let scratch = Scratch::new("backtrace");
    let elf = contract_elf(&scratch.0);
    let (out, _) = decoded_from(
        &Args {
            elf: Some(elf),
            ..Args::default()
        },
        &contract_and_backtrace_stream()[..],
    );
    assert_eq!(
        out,
        "0.500000 CONTRACT E380 voice 7 gone\n0.500000 BACKTRACE (unwound)\n  #0 0x20010004\n  #1 0x20020010\n"
    );
}

/// The simulator's stream: a heartbeat with no build id (a 1 GHz clock), then a record at a host address, then a
/// frame naming it with a u32 argument.
fn self_describing_stream() -> Vec<u8> {
    let mut hb = vec![0u8, 0, 1, 0];
    hb.extend_from_slice(&1_000_000_000u32.to_le_bytes());
    hb.extend_from_slice(&0u64.to_le_bytes());
    hb.extend_from_slice(&0u32.to_le_bytes());
    let mut s = vec![hb.len() as u8];
    s.extend_from_slice(&hb);
    // Record 0x5555_0000 (LEB128), log, info, one u32, channel "audio", format "n={}".
    let id = [0x80, 0x80, 0xd4, 0xaa, 0x05];
    let mut record = vec![6, 0];
    record.extend_from_slice(&id);
    record.extend_from_slice(&[1, 2, 1, 3, 5]);
    record.extend_from_slice(b"audio");
    record.extend_from_slice(&4u16.to_le_bytes());
    record.extend_from_slice(b"n={}");
    s.push(record.len() as u8);
    s.extend_from_slice(&record);
    // The frame, 2000 ns later, argument 9.
    let mut frame = id.to_vec();
    frame.extend_from_slice(&[0xd0, 0x0f, 9, 0, 0, 0]);
    s.push(frame.len() as u8);
    s.extend_from_slice(&frame);
    s
}

#[test]
fn a_stream_that_carries_its_records_decodes_without_an_elf() {
    let (out, err) = decoded_from(&Args::default(), &self_describing_stream()[..]);
    assert_eq!(out, "0.000002 INFO  [audio] n=9\n", "stderr: {err}");
    assert_eq!(err, "");
}

#[test]
fn perfetto_writes_a_spans_slice_on_its_contexts_track() {
    let mut s = self_describing_stream();
    // Record 0x40, a span on "audio" named "block"; its begin then its end, in the audio context (2).
    let mut record = vec![6, 0, 0x40, 3, 0, 0, 5];
    record.extend_from_slice(b"audio");
    record.extend_from_slice(&5u16.to_le_bytes());
    record.extend_from_slice(b"block");
    s.push(record.len() as u8);
    s.extend_from_slice(&record);
    s.extend_from_slice(&[3, 0x40, 10, 2, 3, 0x40, 10, 0x82]);
    let dir = std::env::temp_dir().join(format!("deluge-events-perfetto-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("trace.pftrace");
    let args = Args {
        perfetto: Some(path.clone()),
        ..Args::default()
    };
    let (out, _) = decoded_from(&args, &s[..]);
    assert_eq!(out, "0.000002 INFO  [audio] n=9\n");
    let trace = std::fs::read(&path).unwrap();
    std::fs::remove_dir_all(&dir).unwrap();
    let has = |needle: &[u8]| trace.windows(needle.len()).any(|w| w == needle);
    assert!(has(b"audio") && has(b"block") && has(b"n=9"), "{trace:?}");
}
