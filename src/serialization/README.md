# deluge_serialization

Documents as values: four modules, the stable core the clean save format keeps, and the legacy readers and writers
the save format's steps B and C delete.

Modules:
- `deluge.serialization.value` (`value.cppm`, `value/`): the format-agnostic document tree (`Value`), and the
  streaming `Source` a document is read from and `Sink` it is written to.
- `deluge.serialization.schema` (`schema.cppm`, `schema/`): records described as data, walked to write through a
  `Writer` or read from a `Reader`, with what each read reports (`LoadReport`, `LoadError`, `ParseError`) and the
  schema dumped as data for the schema lock.
- `deluge.serialization.json` (`json.cppm`, `json/`): JSON read and written in stream (`JsonReader`, `JsonWriter`),
  the codec that ties them to a record (`encode_json`, `decode_json`), and the string escape.
- `deluge.serialization.version` (`version.cppm`, `version/`), in `deluge::serialization::version`: semantic
  versions (`SemVer`), the firmware version a document records (`FirmwareVersion`), and the version string the UI
  shows (`DisplayVersion`). `release_version.h` is generated at configure time and imports it.

Legacy headers, each marked with the step that removes it: `parse_xml.h` and `tree.h` (main's XML and the helpers over
a parsed tree, B); `parse_json.h`, `write_json.h` and, in `schema/`, `value_reader.h`, `value_writer.h` and
`value_codec.h` (the whole-document tree the device loads and saves through, C). They import the modules; no unit of
the modules names them, so B and C delete files nothing in the core depends on.

Rules:
- Include only `base/contract/` and `base/text/` beside the standard library (`scripts/layers.toml`): serialization
  is vocabulary and knows no model, plugin or storage type.
- No unit of the modules includes a legacy header, directly or through another header
  (`serialization-modules-no-legacy`). The one exception is the walk's tree-form plugin read (removed by C), in
  `schema/traversal.cpp` and `schema/plugin_node.cpp`, which keep `value_reader.h` and nothing else
  (`serialization-walk-tree-form-only`).
- `parse_xml` reads main's XML only until the firmware writes and reads the clean format alone; new formats are JSON.
