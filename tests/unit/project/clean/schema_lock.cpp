// schema_lock — prints the clean format's schema, every record a song or a preset reaches, as JSON: what
// tests/golden/schema/schema.lock.json records.
#include "project/clean_codec.h"
#include "project/clean_header.h"
#include "project/schema/midi_settings_schema.h"
#include "project/schema/song_schema.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/dump.h"
#include "serialization/write_json.h"

#include <array>
#include <cstdio>

int main() {
	namespace schema = deluge::project::schema;
	const std::array<const deluge::serialization::schema::RecordDesc*, 5> roots{
	    &schema::kSongDesc, &schema::kPresetDesc, &schema::kMidiDeviceSettingsDesc, &schema::kMidiMappingsDesc,
	    &schema::kMidiFollowDesc};
	const auto dump = deluge::serialization::schema::dump_schema(roots, deluge::project::kSchemaRevision);
	std::fputs(deluge::serialization::write_json(dump).c_str(), stdout);
	std::fputc('\n', stdout);
	return 0;
}
