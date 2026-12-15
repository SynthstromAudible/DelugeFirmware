//! The settings pass: a card's old MIDI settings (`SETTINGS/MIDIDevices.XML`, or the card root's from before c1.3,
//! and `SETTINGS/MIDIFollow.XML`) converted to the firmware's `SETTINGS/MIDI/` as the old readers read them. The XML
//! is never changed or removed.
//!
//! What the converter must not copy by hand -- the factory follow map, each old follow tag's params, each device's
//! factory settings, MIDI follow's defaults and the documents' schema revisions -- it reads from
//! `tests/golden/midi/converter_reference.json`, which the firmware's host build writes (gate
//! midi-converter-reference).

pub mod clean;
mod devices;
mod follow;
pub mod json;

use crate::UpgradeError;
use crate::tree::Node;
use json::Value;
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

/// The card's settings folder.
pub const SETTINGS_DIR: &str = "SETTINGS";
/// The device table's file at the card root, where firmware before c1.3 kept it.
pub const ROOT_DEVICES_XML: &str = "MIDIDevices.XML";
/// The device table's file in `SETTINGS/`.
const DEVICES_XML: &str = "MIDIDevices.XML";
/// MIDI follow's file in `SETTINGS/`.
const FOLLOW_XML: &str = "MIDIFollow.XML";
/// The firmware's MIDI settings folder in `SETTINGS/`.
const MIDI_DIR: &str = "MIDI";

/// The firmware's knowledge the converter reads (`converter_reference.json`).
#[derive(Debug, Clone)]
pub struct Reference {
    device_schema: u32,
    mappings_schema: u32,
    follow_schema: u32,
    factory: Vec<(i64, Value)>,
    params: Vec<(String, Value)>,
    devices: Vec<Value>,
    follow_defaults: Value,
}

impl Reference {
    /// Reads a reference the firmware wrote.
    pub fn parse(text: &str) -> Result<Reference, UpgradeError> {
        let root = json::parse(text)?;
        let schema = |kind: &str| {
            root.get("schema")
                .and_then(|s| s.get(kind))
                .and_then(|h| h.get("schema"))
                .and_then(Value::as_int)
                .and_then(|n| u32::try_from(n).ok())
                .ok_or(UpgradeError::Malformed(
                    "reference: a schema revision is missing",
                ))
        };
        let factory = root
            .get("factory")
            .ok_or(UpgradeError::Malformed("reference: no factory map"))?
            .items()
            .iter()
            .filter_map(|binding| {
                let cc = binding.get("control")?.get("number")?.as_int()?;
                Some((cc, binding.get("target")?.clone()))
            })
            .collect();
        let params = match root.get("params") {
            Some(Value::Object(entries)) => entries.clone(),
            _ => return Err(UpgradeError::Malformed("reference: no params")),
        };
        Ok(Reference {
            device_schema: schema("midiDevice")?,
            mappings_schema: schema("midiMappings")?,
            follow_schema: schema("midiFollow")?,
            factory,
            params,
            devices: root
                .get("devices")
                .map(|d| d.items().to_vec())
                .unwrap_or_default(),
            follow_defaults: root
                .get("followDefaults")
                .cloned()
                .ok_or(UpgradeError::Malformed("reference: no follow defaults"))?,
        })
    }

    /// The reference this upgrader was built with.
    pub fn bundled() -> &'static Reference {
        static BUNDLED: OnceLock<Reference> = OnceLock::new();
        BUNDLED.get_or_init(|| {
            Reference::parse(include_str!(
                "../../../../tests/golden/midi/converter_reference.json"
            ))
            .expect("the bundled converter reference reads")
        })
    }

    /// The binding target an old follow file's `tag` named in `scope` (`"sound"` or `"global"`).
    pub fn param(&self, tag: &str, scope: &str) -> Option<Value> {
        let both = self.params.iter().find(|(t, _)| t == tag).map(|(_, v)| v)?;
        both.get(scope).filter(|t| **t != Value::Null).cloned()
    }

    /// MIDI follow's default settings, as `Follow.json`'s body.
    pub fn follow_defaults(&self) -> &Value {
        &self.follow_defaults
    }

    /// The factory map's bindings: each CC and the target it moves, in the map's order.
    fn factory(&self) -> &[(i64, Value)] {
        &self.factory
    }

    /// `device`'s factory settings as a device file's body.
    fn factory_device(&self, device: &Value) -> Option<Value> {
        let kind = device.get("kind")?.as_str()?;
        let found = self.devices.iter().find(|body| {
            let d = body.get("device");
            d.and_then(|d| d.get("kind")).and_then(Value::as_str) == Some(kind)
                && (kind != "usbUpstream" || d.and_then(|d| d.get("port")) == device.get("port"))
        })?;
        let mut body = found.clone();
        body.set("device", device.clone());
        Some(body)
    }
}

/// What the settings pass wrote.
#[derive(Debug, Default)]
pub struct SettingsReport {
    /// Each file written, in the order written.
    pub written: Vec<PathBuf>,
}

/// Converts the old MIDI settings of `card` (a card root, or its `SETTINGS` folder) into its `SETTINGS/MIDI/`. A card
/// with neither file is left as it is.
pub fn convert_settings(
    card: &Path,
    reference: &Reference,
) -> Result<SettingsReport, UpgradeError> {
    let is_settings = card
        .file_name()
        .and_then(|n| n.to_str())
        .is_some_and(|n| n.eq_ignore_ascii_case(SETTINGS_DIR));
    let (root, settings) = if is_settings {
        (card.parent().map(Path::to_path_buf), card.to_path_buf())
    } else {
        (
            Some(card.to_path_buf()),
            child(card, SETTINGS_DIR).unwrap_or_else(|| card.join(SETTINGS_DIR)),
        )
    };
    let devices_xml = child(&settings, DEVICES_XML)
        .or_else(|| root.as_deref().and_then(|r| child(r, ROOT_DEVICES_XML)));
    let follow_xml = child(&settings, FOLLOW_XML);
    let mut report = SettingsReport::default();
    if devices_xml.is_none() && follow_xml.is_none() {
        return Ok(report);
    }

    let midi = child(&settings, MIDI_DIR).unwrap_or_else(|| settings.join(MIDI_DIR));
    if let Some(path) = devices_xml {
        let doc = read_xml(&path)?;
        let devices_dir = child(&midi, "Devices").unwrap_or_else(|| midi.join("Devices"));
        for (label, body) in devices::convert(&doc, reference) {
            let text = clean::document("midiDevice", reference.device_schema, body);
            write(
                &devices_dir.join(format!("{label}.json")),
                &text,
                &mut report,
            )?;
        }
    }
    let doc = follow_xml.map(|path| read_xml(&path)).transpose()?;
    let converted = follow::convert(doc.as_ref(), reference);
    if let Some(bindings) = converted.mappings {
        let mappings_dir = child(&midi, "Mappings").unwrap_or_else(|| midi.join("Mappings"));
        let body = Value::Object(vec![("bindings".into(), bindings)]);
        let text = clean::document("midiMappings", reference.mappings_schema, body);
        write(
            &mappings_dir.join(format!("{}.json", follow::CONVERTED)),
            &text,
            &mut report,
        )?;
    }
    let text = clean::document("midiFollow", reference.follow_schema, converted.follow);
    write(&midi.join("Follow.json"), &text, &mut report)?;
    Ok(report)
}

/// The entry of `dir` named `name` in any case, as FAT finds it.
fn child(dir: &Path, name: &str) -> Option<PathBuf> {
    std::fs::read_dir(dir)
        .ok()?
        .filter_map(Result::ok)
        .find_map(|entry| {
            let found = entry.file_name();
            found
                .to_str()
                .is_some_and(|n| n.eq_ignore_ascii_case(name))
                .then(|| entry.path())
        })
}

fn read_xml(path: &Path) -> Result<Node, UpgradeError> {
    let bytes = std::fs::read(path)?;
    Node::parse_xml(&String::from_utf8_lossy(&bytes))
}

fn write(path: &Path, text: &str, report: &mut SettingsReport) -> Result<(), UpgradeError> {
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent)?;
    }
    std::fs::write(path, text)?;
    report.written.push(path.to_path_buf());
    Ok(())
}

/// A tag's integer as the firmware's XML reader reads one: an optional `-` and the leading decimal digits, else 0.
fn firmware_int(node: Option<&Node>) -> i64 {
    let text = node.and_then(Node::text).unwrap_or_default().trim();
    let (sign, digits) = match text.strip_prefix('-') {
        Some(rest) => (-1, rest),
        None => (1, text),
    };
    let end = digits
        .find(|c: char| !c.is_ascii_digit())
        .unwrap_or(digits.len());
    sign * digits[..end].parse::<i64>().unwrap_or(0)
}

/// A tag's hex number as the firmware's XML reader reads one: `0x` (or not) and the leading hex digits, else 0.
fn firmware_hex(node: Option<&Node>) -> i64 {
    let text = node.and_then(Node::text).unwrap_or_default().trim();
    let digits = text
        .strip_prefix("0x")
        .or_else(|| text.strip_prefix("0X"))
        .unwrap_or(text);
    let end = digits
        .find(|c: char| !c.is_ascii_hexdigit())
        .unwrap_or(digits.len());
    i64::from_str_radix(&digits[..end], 16).unwrap_or(0)
}

/// A device reference an old file names by its attributes (`port`, or `name`, `vendorId`, `productId`, `hostPort`),
/// as `MIDIDeviceManager::readDeviceReferenceFromFile` read it; none when it names no device.
fn device_reference(node: &Node) -> Option<Value> {
    if let Some(port) = node.get("port").and_then(Node::text) {
        return match port {
            "din" => Some(din()),
            "upstreamUSB" => Some(upstream(1)),
            "upstreamUSB2" => Some(upstream(2)),
            "upstreamUSB3" => Some(upstream(3)),
            _ => None,
        };
    }
    let name = node.get("name").and_then(Node::text).unwrap_or_default();
    let vendor = firmware_hex(node.get("vendorId"));
    if name.is_empty() && vendor == 0 {
        return None;
    }
    Some(downstream(
        name,
        vendor,
        firmware_hex(node.get("productId")),
        host_port(node.get("hostPort")),
    ))
}

/// A `hostPort` the firmware kept: 1 to the host's ports.
fn host_port(node: Option<&Node>) -> Option<i64> {
    node.map(|n| firmware_int(Some(n)))
        .filter(|n| (1..=i64::from(MAX_HOST_PORT)).contains(n))
}

/// The most downstream ports a USB host port names (`deluge::project::kMaxHostPort`).
const MAX_HOST_PORT: u8 = 16;

fn din() -> Value {
    Value::Object(vec![("kind".into(), Value::str("din"))])
}

fn upstream(port: i64) -> Value {
    Value::Object(vec![
        ("kind".into(), Value::str("usbUpstream")),
        ("port".into(), Value::Int(port)),
    ])
}

fn downstream(name: &str, vendor: i64, product: i64, port: Option<i64>) -> Value {
    Value::Object(vec![
        ("kind".into(), Value::str("usbDownstream")),
        ("name".into(), Value::str(name)),
        ("vendorId".into(), Value::Str(format!("0x{vendor:04x}"))),
        ("productId".into(), Value::Str(format!("0x{product:04x}"))),
        ("port".into(), port.map_or(Value::Null, Value::Int)),
    ])
}
