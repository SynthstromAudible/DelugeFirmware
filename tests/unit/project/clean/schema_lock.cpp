// schema_lock — prints the clean format's schema, every record a song or a preset reaches, as JSON: what
// tests/golden/schema/schema.lock.json records. Its `nodes` list each plugin node: its name, its version and every
// record it reaches, which check_schema_lock.py ties together (a record a node reaches changes only with the node's
// version).
#include "effects/schema/chain_node.h"
#include "instruments/classic/schema/sound.h"
#include "project/clean_header.h"
#include "project/schema/midi_settings_schema.h"
#include "project/schema/plugin_nodes.h"
#include "project/schema/song_schema.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/dump.h"
import deluge.serialization.value;
#include "serialization/write_json.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

namespace {

namespace sch = deluge::serialization::schema;
using deluge::serialization::Value;

/// A plugin node's entry: @p name, @p version and the name of every record @p root reaches, @p root's last.
Value node(std::string_view name, uint32_t version, const sch::RecordDesc& root) {
	const std::array<const sch::RecordDesc*, 1> roots{&root};
	const Value reached = sch::dump_schema(roots, 0);
	Value records = Value::make_array();
	for (const Value& record : reached.find("records")->items()) {
		records.append(*record.find("name"));
	}
	Value entry = Value::make_map();
	entry.set("name", Value::make_text(std::string{name}));
	entry.set("version", Value::make_integer(version));
	entry.set("records", std::move(records));
	return entry;
}

} // namespace

int main() {
	namespace schema = deluge::project::schema;
	// The plugin nodes' entries are roots of their own: the walk reaches them through their plugins' ops.
	const std::array<const deluge::serialization::schema::RecordDesc*, 7> roots{
	    &schema::kSongDesc,
	    &schema::kPresetDesc,
	    &schema::kMidiDeviceSettingsDesc,
	    &schema::kMidiMappingsDesc,
	    &schema::kMidiFollowDesc,
	    &deluge::effects::schema::kChainNodeDesc,
	    &deluge::instruments::classic::schema::kSoundStateDesc};
	auto dump = deluge::serialization::schema::dump_schema(roots, deluge::project::kSchemaRevision);
	Value nodes = Value::make_array();
	nodes.append(node("instrumentState", schema::kInstrumentStateVersion,
	                  deluge::instruments::classic::schema::kSoundStateDesc));
	nodes.append(node("chainState", schema::kChainStateVersion, deluge::effects::schema::kChainNodeDesc));
	dump.set("nodes", std::move(nodes));
	std::fputs(deluge::serialization::write_json(dump).c_str(), stdout);
	std::fputc('\n', stdout);
	return 0;
}
