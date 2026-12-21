# deluge_serialization

Documents as values: the format-agnostic `Value` tree (`value.h`, `tree.h`), JSON and Deluge-XML parsing
(`parse_json.h`, `parse_xml.h`), JSON writing and escaping (`write_json.h`, `json_escape.h`), streaming sources and
sinks (`source.h`, `sink.h`), firmware versions (`firmware_version.h`, `semver.h`,
`deluge.serialization.display_version`), and `schema/`: records written and read through descriptors, over a Value tree
or streamed JSON, with the schema dumped as data for the schema lock.

Rules:
- Include only `base/panic.h` and the standard library (`scripts/layers.toml`): serialization is vocabulary and
  knows no model, plugin or storage type.
- `parse_xml` reads main's XML only until the firmware writes and reads the clean format alone; new formats are JSON.
