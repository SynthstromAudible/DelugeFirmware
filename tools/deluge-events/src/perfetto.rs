//! A Perfetto trace (`protos/perfetto/trace/trace.proto`), written by hand: the TracePacket subset a capture needs.
//! Track descriptors, slices, counters, instants and interned slice names, all on one packet sequence.

use std::collections::HashMap;

/// The one packet sequence's id.
const SEQUENCE: u64 = 1;

// TracePacket fields.
const PACKET: u64 = 1;
const TIMESTAMP: u64 = 8;
const SEQUENCE_ID: u64 = 10;
const TRACK_EVENT: u64 = 11;
const INTERNED_DATA: u64 = 12;
const SEQUENCE_FLAGS: u64 = 13;
const TRACK_DESCRIPTOR: u64 = 60;
// sequence_flags values.
const INCREMENTAL_STATE_CLEARED: u64 = 1;
const NEEDS_INCREMENTAL_STATE: u64 = 2;
// TrackDescriptor fields.
const UUID: u64 = 1;
const NAME: u64 = 2;
const PARENT_UUID: u64 = 5;
const COUNTER: u64 = 8;
// TrackEvent fields and types.
const TYPE: u64 = 9;
const NAME_IID: u64 = 10;
const TRACK_UUID: u64 = 11;
const COUNTER_VALUE: u64 = 30;
const DOUBLE_COUNTER_VALUE: u64 = 44;
const SLICE_BEGIN: u64 = 1;
const SLICE_END: u64 = 2;
const INSTANT: u64 = 3;
const COUNTER_SAMPLE: u64 = 4;
// InternedData and EventName fields.
const EVENT_NAMES: u64 = 2;
const IID: u64 = 1;

fn put_leb(out: &mut Vec<u8>, mut v: u64) {
    loop {
        let b = (v & 0x7f) as u8;
        v >>= 7;
        if v == 0 {
            out.push(b);
            return;
        }
        out.push(b | 0x80);
    }
}

fn varint(out: &mut Vec<u8>, field: u64, v: u64) {
    put_leb(out, field << 3);
    put_leb(out, v);
}

fn fixed64(out: &mut Vec<u8>, field: u64, v: u64) {
    put_leb(out, (field << 3) | 1);
    out.extend_from_slice(&v.to_le_bytes());
}

/// A counter sample: an integer (`counter_value`, an int64: a negative one is its two's complement) or a double.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Sample {
    Int(i64),
    Double(f64),
}

fn bytes(out: &mut Vec<u8>, field: u64, b: &[u8]) {
    put_leb(out, (field << 3) | 2);
    put_leb(out, b.len() as u64);
    out.extend_from_slice(b);
}

/// One trace, built in memory; `finish` gives its bytes.
#[derive(Default)]
pub struct Writer {
    out: Vec<u8>,
    /// Each track's uuid, by whether it is a counter track and its name: a counter never shares a slice track.
    tracks: HashMap<(bool, String), u64>,
    names: HashMap<String, u64>,
    /// The slices open on each context's track.
    open: HashMap<u8, u32>,
    /// The contexts the stream named (an interrupt's slot).
    context_names: HashMap<u8, String>,
    /// Each task's poll in progress, and when it was last woken and not yet polled.
    task_open: HashMap<String, bool>,
    task_woken: HashMap<String, u64>,
    started: bool,
}

impl Writer {
    pub fn new() -> Self {
        Self::default()
    }

    /// Names context @p context's track @p name, from its next slice on.
    pub fn name_context(&mut self, context: u8, name: &str) {
        self.context_names.insert(context, name.into());
    }

    /// The name of context @p context's track: the tiers by name, a context the stream named by that, any other id
    /// by number.
    pub fn context_name(&self, context: u8) -> String {
        match context {
            0 => "interaction".into(),
            1 => "storage".into(),
            2 => "audio".into(),
            n => self
                .context_names
                .get(&n)
                .cloned()
                .unwrap_or_else(|| format!("context {n}")),
        }
    }

    /// A span's start on @p context's track at @p ts_ns, named @p name.
    pub fn slice_begin(&mut self, context: u8, ts_ns: u64, name: &str) {
        let track = self.track(&self.context_name(context), false);
        *self.open.entry(context).or_default() += 1;
        self.event(ts_ns, track, SLICE_BEGIN, Some(name), None);
    }

    /// The end of @p context's innermost open span at @p ts_ns; nothing when none is open (its begin was lost).
    pub fn slice_end(&mut self, context: u8, ts_ns: u64) {
        let Some(depth) = self.open.get_mut(&context).filter(|d| **d > 0) else {
            return;
        };
        *depth -= 1;
        let track = self.track(&self.context_name(context), false);
        self.event(ts_ns, track, SLICE_END, None, None);
    }

    /// Ends every open slice at @p ts_ns: the stream lost frames here, so no end before this point is still to come
    /// in order, and one after it must not close a slice begun before.
    pub fn end_all(&mut self, ts_ns: u64) {
        let mut open: Vec<(u8, u32)> = self.open.drain().filter(|&(_, d)| d > 0).collect();
        open.sort_unstable();
        for (context, depth) in open {
            let track = self.track(&self.context_name(context), false);
            for _ in 0..depth {
                self.event(ts_ns, track, SLICE_END, None, None);
            }
        }
    }

    /// Task @p task was woken at @p ts_ns: its next poll's wait is counted from here.
    pub fn task_ready(&mut self, task: &str, ts_ns: u64) {
        self.task_woken.entry(task.to_owned()).or_insert(ts_ns);
    }

    /// A poll of task @p task begins at @p ts_ns: a slice on its track `task <task>`, under executor @p executor's
    /// track, and its wait since it was woken a sample of the counter `<task> wait us`.
    pub fn task_begin(&mut self, executor: &str, task: &str, ts_ns: u64) {
        let parent = self.track(executor, false);
        let track = self.track_in(&format!("task {task}"), false, Some(parent));
        self.task_open.insert(task.to_owned(), true);
        self.event(ts_ns, track, SLICE_BEGIN, Some(task), None);
        if let Some(woken) = self.task_woken.remove(task) {
            let wait_us = ts_ns.saturating_sub(woken) as f64 / 1_000.0;
            self.counter(&format!("{task} wait us"), ts_ns, Sample::Double(wait_us));
        }
    }

    /// Task @p task's poll returned at @p ts_ns; nothing when none is open (its begin was lost).
    pub fn task_end(&mut self, task: &str, ts_ns: u64) {
        if self.task_open.insert(task.to_owned(), false) == Some(true) {
            let track = self.track(&format!("task {task}"), false);
            self.event(ts_ns, track, SLICE_END, None, None);
        }
    }

    /// A sample of the counter track named @p name.
    pub fn counter(&mut self, name: &str, ts_ns: u64, value: Sample) {
        let track = self.track(name, true);
        self.event(ts_ns, track, COUNTER_SAMPLE, None, Some(value));
    }

    /// A moment on the `log` track, named @p name.
    pub fn instant(&mut self, ts_ns: u64, name: &str) {
        let track = self.track("log", false);
        self.event(ts_ns, track, INSTANT, Some(name), None);
    }

    /// The trace's bytes.
    pub fn finish(self) -> Vec<u8> {
        self.out
    }

    /// Appends a packet with @p body: every packet is on the one sequence, and the first clears its interned state.
    fn packet(&mut self, mut body: Vec<u8>) {
        varint(&mut body, SEQUENCE_ID, SEQUENCE);
        let flags = if std::mem::replace(&mut self.started, true) {
            NEEDS_INCREMENTAL_STATE
        } else {
            INCREMENTAL_STATE_CLEARED | NEEDS_INCREMENTAL_STATE
        };
        varint(&mut body, SEQUENCE_FLAGS, flags);
        bytes(&mut self.out, PACKET, &body);
    }

    /// The uuid of the track named @p name, its descriptor written the first time.
    fn track(&mut self, name: &str, counter: bool) -> u64 {
        self.track_in(name, counter, None)
    }

    /// The uuid of the track named @p name, its descriptor written the first time, under @p parent's track.
    fn track_in(&mut self, name: &str, counter: bool, parent: Option<u64>) -> u64 {
        let key = (counter, name.to_owned());
        if let Some(&uuid) = self.tracks.get(&key) {
            return uuid;
        }
        let uuid = self.tracks.len() as u64 + 1;
        self.tracks.insert(key, uuid);
        let mut descriptor = Vec::new();
        varint(&mut descriptor, UUID, uuid);
        bytes(&mut descriptor, NAME, name.as_bytes());
        if let Some(parent) = parent {
            varint(&mut descriptor, PARENT_UUID, parent);
        }
        if counter {
            bytes(&mut descriptor, COUNTER, &[]);
        }
        let mut body = Vec::new();
        bytes(&mut body, TRACK_DESCRIPTOR, &descriptor);
        self.packet(body);
        uuid
    }

    /// A track event; a name is interned, its entry in the packet that first uses it.
    fn event(
        &mut self,
        ts_ns: u64,
        track: u64,
        kind: u64,
        name: Option<&str>,
        value: Option<Sample>,
    ) {
        let mut body = Vec::new();
        varint(&mut body, TIMESTAMP, ts_ns);
        let mut event = Vec::new();
        varint(&mut event, TYPE, kind);
        if let Some(name) = name {
            let next = self.names.len() as u64 + 1;
            let iid = *self.names.entry(name.to_owned()).or_insert(next);
            if iid == next {
                let mut entry = Vec::new();
                varint(&mut entry, IID, iid);
                bytes(&mut entry, NAME, name.as_bytes());
                let mut interned = Vec::new();
                bytes(&mut interned, EVENT_NAMES, &entry);
                bytes(&mut body, INTERNED_DATA, &interned);
            }
            varint(&mut event, NAME_IID, iid);
        }
        varint(&mut event, TRACK_UUID, track);
        match value {
            Some(Sample::Int(v)) => varint(&mut event, COUNTER_VALUE, v as u64),
            Some(Sample::Double(v)) => fixed64(&mut event, DOUBLE_COUNTER_VALUE, v.to_bits()),
            None => {}
        }
        bytes(&mut body, TRACK_EVENT, &event);
        self.packet(body);
    }
}
