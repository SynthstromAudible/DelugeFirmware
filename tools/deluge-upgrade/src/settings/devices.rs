//! `MIDIDevices.XML` as the old device manager read it (`MIDIDeviceManager::parseDevices`, `readDeviceTag`,
//! `readPort`, `readAHostedDeviceFromFile`): each device's settings start from its factory settings and take the
//! file's entries in order. A device whose settings end up its factory ones gets no file.

use super::json::Value;
use super::{Reference, din, downstream, firmware_hex, firmware_int, host_port, upstream};
use crate::tree::Node;

/// The lowest last member channel of a lower zone that is off, and the highest first member of an upper one.
const LOWER_OFF: i64 = 0;
const UPPER_OFF: i64 = 15;

/// One direction's MPE zones as the firmware holds them (`deluge::midi::MpeZones`): the lower zone's last member
/// channel and the upper zone's.
#[derive(Clone, Copy, PartialEq, Eq)]
struct Zones {
    lower_last: i64,
    upper_last: i64,
}

impl Zones {
    fn of(counts: Option<&Value>) -> Zones {
        let count = |key| {
            counts
                .and_then(|c| c.get(key))
                .and_then(Value::as_int)
                .unwrap_or(0)
        };
        Zones {
            lower_last: count("lowerMembers"),
            upper_last: UPPER_OFF - count("upperMembers"),
        }
    }

    /// `MpeZones::set_yielding`: the zone set moves out of the other's way.
    fn set_yielding(&mut self, lower: bool, members: i64) {
        if lower {
            self.lower_last = members;
            if self.upper_last <= 1 {
                self.lower_last = LOWER_OFF;
            } else if self.upper_last <= 14 && self.lower_last >= self.upper_last {
                self.lower_last = self.upper_last - 1;
            }
        } else {
            self.upper_last = UPPER_OFF - members;
            if self.lower_last >= 14 {
                self.upper_last = UPPER_OFF;
            } else if self.lower_last >= 1 && self.upper_last <= self.lower_last {
                self.upper_last = self.lower_last + 1;
            }
        }
    }

    fn counts(&self) -> Value {
        Value::Object(vec![
            ("lowerMembers".into(), Value::Int(self.lower_last)),
            (
                "upperMembers".into(),
                Value::Int(UPPER_OFF - self.upper_last),
            ),
        ])
    }
}

/// One device's settings while the file is read.
struct Device {
    reference: Value,
    factory: Value,
    send_clock: bool,
    receive_clock: bool,
    thru: bool,
    relative: bool,
    velocity_to_level: i64,
    zones: [Zones; 2],
}

impl Device {
    fn new(reference: Value, factory: Value) -> Device {
        let connection = factory.get("connection");
        let flag = |key| {
            connection
                .and_then(|c| c.get(key))
                .and_then(Value::as_bool)
                .unwrap_or(false)
        };
        let zones = factory.get("zones");
        Device {
            send_clock: flag("sendClock"),
            receive_clock: flag("receiveClock"),
            thru: flag("thru"),
            relative: flag("relative"),
            velocity_to_level: connection
                .and_then(|c| c.get("velocityToLevel"))
                .and_then(Value::as_int)
                .unwrap_or(0),
            zones: [
                Zones::of(zones.and_then(|z| z.get("in"))),
                Zones::of(zones.and_then(|z| z.get("out"))),
            ],
            reference,
            factory,
        }
    }

    /// `readDeviceTag`: one entry of a device's element; a tag it does not read is skipped.
    fn read_tag(&mut self, tag: &str, node: &Node) {
        match tag {
            "input" => self.read_port(0, node),
            "output" => self.read_port(1, node),
            "defaultVolumeVelocitySensitivity" => self.velocity_to_level = firmware_int(Some(node)),
            "sendClock" => self.send_clock = firmware_int(Some(node)) != 0,
            "receiveClock" => self.receive_clock = firmware_int(Some(node)) != 0,
            "is_relative" => self.relative = firmware_int(Some(node)) != 0,
            "midi_thru" => self.thru = firmware_int(Some(node)) != 0,
            _ => {}
        }
    }

    /// `readPort`: a zone the port already holds (an MCM, the user or its factory settings set it) is left.
    fn read_port(&mut self, direction: usize, node: &Node) {
        let zones = &mut self.zones[direction];
        for (tag, zone) in node.entries() {
            let lower = match tag.as_str() {
                "mpeLowerZone" => true,
                "mpeUpperZone" => false,
                _ => continue,
            };
            for (key, value) in zone.entries() {
                if key != "numMemberChannels" {
                    continue;
                }
                let unset = if lower {
                    zones.lower_last == LOWER_OFF
                } else {
                    zones.upper_last == UPPER_OFF
                };
                let members = firmware_int(Some(value));
                if unset && (0..16).contains(&members) {
                    zones.set_yielding(lower, members);
                }
            }
        }
    }

    fn body(&self) -> Value {
        let mut body = self.factory.clone();
        let mut connection = body
            .get("connection")
            .cloned()
            .unwrap_or_else(Value::object);
        connection.set("sendClock", Value::Bool(self.send_clock));
        connection.set("receiveClock", Value::Bool(self.receive_clock));
        connection.set("thru", Value::Bool(self.thru));
        connection.set("relative", Value::Bool(self.relative));
        connection.set("velocityToLevel", Value::Int(self.velocity_to_level));
        body.set("connection", connection);
        let mut zones = body.get("zones").cloned().unwrap_or_else(Value::object);
        zones.set("in", self.zones[0].counts());
        zones.set("out", self.zones[1].counts());
        body.set("zones", zones);
        body
    }
}

/// The device files `doc` gives: each configured device's label and body, labels told apart as the firmware does.
pub(super) fn convert(doc: &Node, reference: &Reference) -> Vec<(String, Value)> {
    let mut devices: Vec<Device> = Vec::new();
    let Some(root) = doc.get("midiDevices") else {
        return Vec::new();
    };
    for (tag, node) in root.entries() {
        let named = match tag.as_str() {
            "dinPorts" => din(),
            "upstreamUSBDevice" => upstream(1),
            "upstreamUSBDevice2" => upstream(2),
            "upstreamUSBDevice3" => upstream(3),
            "hostedUSBDevice" => {
                read_hosted(node, reference, &mut devices);
                continue;
            }
            _ => continue,
        };
        if let Some(device) = device_for(&named, reference, &mut devices) {
            for (key, value) in node.entries() {
                device.read_tag(key, value);
            }
        }
    }
    let mut files: Vec<(String, Value)> = Vec::new();
    for device in &devices {
        let body = device.body();
        if body == device.factory {
            continue;
        }
        let base = base_label(&device.reference);
        let mut label = base.clone();
        let mut suffix = 2;
        while files.iter().any(|(taken, _)| *taken == label) {
            label = format!("{base} ({suffix})");
            suffix += 1;
        }
        files.push((label, body));
    }
    files
}

/// The device `reference` names, made from its factory settings at its first mention.
fn device_for<'a>(
    reference: &Value,
    known: &Reference,
    devices: &'a mut Vec<Device>,
) -> Option<&'a mut Device> {
    if let Some(at) = devices.iter().position(|d| d.reference == *reference) {
        return Some(&mut devices[at]);
    }
    let factory = known.factory_device(reference)?;
    devices.push(Device::new(reference.clone(), factory));
    devices.last_mut()
}

/// `readAHostedDeviceFromFile`: the entry's identity, then its settings into the port it names, or (it names none:
/// written before ports were told apart) into the device on any port. A setting before the identity is dropped.
fn read_hosted(node: &Node, reference: &Reference, devices: &mut Vec<Device>) {
    let (mut name, mut vendor, mut product, mut port) = (String::new(), 0, 0, None);
    let mut into: Option<Value> = None;
    for (key, value) in node.entries() {
        match key.as_str() {
            "name" => name = value.text().unwrap_or_default().to_string(),
            "vendorId" => vendor = firmware_hex(Some(value)),
            "productId" => product = firmware_hex(Some(value)),
            "hostPort" => port = host_port(Some(value)),
            _ => {
                if into.is_none() && (!name.is_empty() || vendor != 0) {
                    into = Some(downstream(&name, vendor, product, port));
                }
                if let Some(device) = into
                    .as_ref()
                    .and_then(|r| device_for(r, reference, devices))
                {
                    device.read_tag(key, value);
                }
            }
        }
    }
}

/// The characters a FAT file name can't hold.
const NOT_IN_FILE_NAMES: &str = "\"*/:<>?\\|";

/// `deluge::project::device_label`'s base: a device's file name before any collision suffix.
fn base_label(device: &Value) -> String {
    match device.get("kind").and_then(Value::as_str) {
        Some("din") => "DIN".into(),
        Some("usbUpstream") => match device.get("port").and_then(Value::as_int) {
            Some(2) => "USB MPE".into(),
            Some(3) => "USB SysEx".into(),
            _ => "USB MIDI".into(),
        },
        _ => {
            let name = device
                .get("name")
                .and_then(Value::as_str)
                .unwrap_or_default();
            let mut label: String = name
                .chars()
                .map(|c| {
                    if (c as u32) < 0x20 || NOT_IN_FILE_NAMES.contains(c) {
                        '_'
                    } else {
                        c
                    }
                })
                .collect();
            if let Some(port) = device.get("port").and_then(Value::as_int) {
                label += &format!(" port {port}");
            }
            label
        }
    }
}
