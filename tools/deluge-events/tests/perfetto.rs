//! The Perfetto writer's trace, read back with a minimal protobuf reader.

use deluge_events::perfetto::Writer;

/// One field of a protobuf message: (field number, varint value, length-delimited bytes).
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
    for context in [0, 1, 2, 16 + 7] {
        w.slice_begin(context, 0, "x");
    }
    let names: Vec<String> = tracks(&packets(&w.finish()))
        .into_iter()
        .map(|t| t.1)
        .collect();
    assert_eq!(names, ["interaction", "storage", "audio", "irq 7"]);
}

#[test]
fn a_counter_sample_lands_on_its_own_counter_track() {
    let mut w = Writer::new();
    w.counter("refill queue", 5_000, 7);
    w.counter("refill queue", 6_000, 9);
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
