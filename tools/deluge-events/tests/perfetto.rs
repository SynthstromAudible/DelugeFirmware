//! The Perfetto writer's trace, read back with a minimal protobuf reader.

use deluge_events::perfetto::{Sample, Writer};

/// One field of a protobuf message: (field number, varint or fixed64 value, length-delimited bytes).
type Field = (u64, u64, Vec<u8>);

fn read_leb(b: &mut &[u8]) -> u64 {
    let mut v = 0u64;
    for i in 0.. {
        let byte = b[0];
        *b = &b[1..];
        v |= u64::from(byte & 0x7f) << (7 * i);
        if byte & 0x80 == 0 {
            break;
        }
    }
    v
}

fn fields(mut b: &[u8]) -> Vec<Field> {
    let mut out = Vec::new();
    while !b.is_empty() {
        let key = read_leb(&mut b);
        match key & 7 {
            0 => out.push((key >> 3, read_leb(&mut b), vec![])),
            1 => {
                let (word, rest) = b.split_first_chunk::<8>().expect("a fixed64 holds 8 bytes");
                out.push((key >> 3, u64::from_le_bytes(*word), vec![]));
                b = rest;
            }
            2 => {
                let n = read_leb(&mut b) as usize;
                out.push((key >> 3, 0, b[..n].to_vec()));
                b = &b[n..];
            }
            w => panic!("wire type {w}"),
        }
    }
    out
}

fn get(message: &[Field], field: u64) -> Option<&Field> {
    message.iter().find(|f| f.0 == field)
}

fn packets(trace: &[u8]) -> Vec<Vec<Field>> {
    fields(trace)
        .into_iter()
        .inspect(|f| assert_eq!(f.0, 1, "a Trace holds only packets"))
        .map(|f| fields(&f.2))
        .collect()
}

/// Each track descriptor's (uuid, name, is a counter track).
fn tracks(packets: &[Vec<Field>]) -> Vec<(u64, String, bool)> {
    packets
        .iter()
        .filter_map(|p| get(p, 60))
        .map(|d| {
            let d = fields(&d.2);
            (
                get(&d, 1).unwrap().1,
                String::from_utf8(get(&d, 2).unwrap().2.clone()).unwrap(),
                get(&d, 8).is_some(),
            )
        })
        .collect()
}

/// Each track descriptor's (name, its parent's name).
fn parents(packets: &[Vec<Field>]) -> Vec<(String, Option<String>)> {
    let all = tracks(packets);
    let name_of = |uuid: u64| all.iter().find(|t| t.0 == uuid).map(|t| t.1.clone());
    packets
        .iter()
        .filter_map(|p| get(p, 60))
        .map(|d| {
            let d = fields(&d.2);
            (
                String::from_utf8(get(&d, 2).unwrap().2.clone()).unwrap(),
                get(&d, 5).and_then(|f| name_of(f.1)),
            )
        })
        .collect()
}

/// Each track event's (timestamp, type, track uuid, counter value).
fn events(packets: &[Vec<Field>]) -> Vec<(u64, u64, u64, Option<u64>)> {
    packets
        .iter()
        .filter_map(|p| {
            let ev = fields(&get(p, 11)?.2);
            Some((
                get(p, 8)?.1,
                get(&ev, 9)?.1,
                get(&ev, 11)?.1,
                get(&ev, 30).map(|f| f.1),
            ))
        })
        .collect()
}

#[test]
fn a_span_becomes_a_slice_on_its_contexts_track() {
    let mut w = Writer::new();
    w.slice_begin(2, 1_000, "block");
    w.slice_end(2, 3_000);
    let p = packets(&w.finish());
    let t = tracks(&p);
    assert_eq!(t.len(), 1);
    assert_eq!((t[0].1.as_str(), t[0].2), ("audio", false));
    assert_eq!(
        events(&p),
        vec![(1_000, 1, t[0].0, None), (3_000, 2, t[0].0, None)]
    );
}

#[test]
fn each_context_has_its_own_named_track() {
    let mut w = Writer::new();
    for context in [0, 1, 2, 23] {
        w.slice_begin(context, 0, "x");
    }
    let names: Vec<String> = tracks(&packets(&w.finish()))
        .into_iter()
        .map(|t| t.1)
        .collect();
    assert_eq!(names, ["interaction", "storage", "audio", "context 23"]);
}

#[test]
fn a_named_context_takes_its_name() {
    let mut w = Writer::new();
    w.name_context(16, "irq 73");
    w.slice_begin(16, 0, "dma");
    w.slice_begin(17, 0, "x");
    let names: Vec<String> = tracks(&packets(&w.finish()))
        .into_iter()
        .map(|t| t.1)
        .collect();
    assert_eq!(names, ["irq 73", "context 17"]);
}

#[test]
fn a_slice_open_when_its_context_is_named_ends_on_the_track_it_began_on() {
    let mut w = Writer::new();
    w.slice_begin(17, 1_000, "handler");
    w.name_context(17, "irq 73");
    w.slice_end(17, 2_000);
    w.slice_begin(17, 3_000, "dma");
    w.end_all(4_000);
    let p = packets(&w.finish());
    let t = tracks(&p);
    let uuid = |name: &str| t.iter().find(|t| t.1 == name).unwrap().0;
    let (before, after) = (uuid("context 17"), uuid("irq 73"));
    assert_eq!(
        events(&p),
        vec![
            (1_000, 1, before, None),
            (2_000, 2, before, None),
            (3_000, 1, after, None),
            (4_000, 2, after, None),
        ]
    );
}

#[test]
fn a_tasks_polls_are_slices_on_its_track_under_its_executor_and_its_wait_a_counter() {
    let mut w = Writer::new();
    w.task_ready("heartbeat_task", 100_000);
    w.task_begin("AUDIO_EXEC", "heartbeat_task", 130_000);
    w.task_end("heartbeat_task", 180_000);
    // An end with no begin (lost before the capture) is not a slice.
    w.task_end("pic_pump", 190_000);
    let p = packets(&w.finish());
    assert_eq!(
        parents(&p),
        [
            ("AUDIO_EXEC".to_string(), None),
            (
                "task heartbeat_task".to_string(),
                Some("AUDIO_EXEC".to_string())
            ),
            ("heartbeat_task wait us".to_string(), None),
        ]
    );
    let t = tracks(&p);
    let task = t[1].0;
    let slices: Vec<(u64, u64)> = events(&p)
        .into_iter()
        .filter(|e| e.2 == task)
        .map(|e| (e.0, e.1))
        .collect();
    assert_eq!(slices, [(130_000, 1), (180_000, 2)]);
    let wait: Vec<(u64, Option<u64>)> = p
        .iter()
        .filter_map(|p| {
            let ev = fields(&get(p, 11)?.2);
            (get(&ev, 11)?.1 == t[2].0).then(|| (get(p, 8).unwrap().1, get(&ev, 44).map(|f| f.1)))
        })
        .collect();
    assert_eq!(wait, [(130_000, Some(30.0f64.to_bits()))]);
}

#[test]
fn a_counter_sample_lands_on_its_own_counter_track() {
    let mut w = Writer::new();
    w.counter("refill queue", 5_000, Sample::Int(7));
    w.counter("refill queue", 6_000, Sample::Int(9));
    let p = packets(&w.finish());
    let t = tracks(&p);
    assert_eq!(t, vec![(t[0].0, "refill queue".to_string(), true)]);
    assert_eq!(
        events(&p),
        vec![(5_000, 4, t[0].0, Some(7)), (6_000, 4, t[0].0, Some(9))]
    );
}

#[test]
fn a_log_line_is_an_instant_on_the_log_track() {
    let mut w = Writer::new();
    w.instant(10, "STREAM-BENCH-DONE");
    let p = packets(&w.finish());
    assert_eq!(tracks(&p)[0].1, "log");
    assert_eq!(events(&p)[0].1, 3);
}

#[test]
fn slice_names_are_interned_once_and_the_first_packet_clears_state() {
    let mut w = Writer::new();
    for t in 0..3 {
        w.slice_begin(0, t * 10, "ui frame");
        w.slice_end(0, t * 10 + 5);
    }
    let p = packets(&w.finish());
    let interned: Vec<_> = p.iter().filter_map(|pk| get(pk, 12)).collect();
    assert_eq!(interned.len(), 1);
    let name = fields(&get(&fields(&interned[0].2), 2).unwrap().2);
    assert_eq!(get(&name, 2).unwrap().2, b"ui frame");
    assert_eq!(get(&p[0], 13).unwrap().1, 3);
    assert!(p[1..].iter().all(|pk| get(pk, 13).unwrap().1 == 2));
    assert!(p.iter().all(|pk| get(pk, 10).unwrap().1 == 1));
}

#[test]
fn an_end_whose_begin_was_lost_closes_nothing() {
    let mut w = Writer::new();
    w.slice_begin(2, 1_000, "block");
    w.slice_end(2, 2_000);
    w.slice_end(2, 3_000); // its begin was dropped
    let p = packets(&w.finish());
    let types: Vec<u64> = events(&p).iter().map(|e| e.1).collect();
    assert_eq!(types, [1, 2]);
}

#[test]
fn a_drop_ends_every_open_slice_and_later_ends_close_nothing() {
    let mut w = Writer::new();
    w.slice_begin(2, 1_000, "block");
    w.slice_begin(2, 1_100, "players");
    w.slice_begin(0, 1_200, "oled");
    w.end_all(1_500);
    w.slice_end(2, 1_600); // players' end, after the frames lost at the drop
    w.slice_end(2, 1_700); // block's end
    w.slice_begin(2, 2_000, "block");
    w.slice_end(2, 2_100);
    let p = packets(&w.finish());
    let ends: Vec<u64> = events(&p)
        .iter()
        .filter(|e| e.1 == 2)
        .map(|e| e.0)
        .collect();
    assert_eq!(ends, [1_500, 1_500, 1_500, 2_100]);
}

#[test]
fn a_double_sample_is_a_double_counter_value() {
    let mut w = Writer::new();
    w.counter("gain", 1_000, Sample::Double(-0.5));
    w.counter("depth", 2_000, Sample::Int(-3));
    let p = packets(&w.finish());
    let values: Vec<(Option<u64>, Option<u64>)> = p
        .iter()
        .filter_map(|p| {
            let ev = fields(&get(p, 11)?.2);
            Some((get(&ev, 30).map(|f| f.1), get(&ev, 44).map(|f| f.1)))
        })
        .collect();
    assert_eq!(
        values,
        [
            (None, Some((-0.5f64).to_bits())),
            (Some((-3i64) as u64), None)
        ]
    );
}

#[test]
fn a_counter_named_like_a_context_has_its_own_counter_track() {
    let mut w = Writer::new();
    w.slice_begin(2, 0, "block");
    w.counter("audio", 10, Sample::Int(1));
    let t = tracks(&packets(&w.finish()));
    assert_eq!(t.len(), 2);
    assert_eq!((t[0].1.as_str(), t[0].2), ("audio", false));
    assert_eq!((t[1].1.as_str(), t[1].2), ("audio", true));
}
