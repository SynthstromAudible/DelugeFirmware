#include "project/clean_codec.h"

#include "project/clean_header.h"
#include "project/controller_mapping.h"
#include "project/doc_note_row.h"
#include "project/document.h"
#include "project/mapping_table.h"
#include "project/note_codec.h"

#include "project/preset_document.h"
#include "project/schema/plugin_nodes.h"
#include "project/schema/song_schema.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/report.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace deluge::project {
namespace {

namespace sch = serialization::schema;
using serialization::Value;

constexpr std::string_view kSongKind = "song";
constexpr std::string_view kPresetKind = "preset";

template <typename... Fs>
struct Overloaded : Fs... {
	using Fs::operator()...;
};

template <typename R>
Value document(std::string_view kind, sch::Schema<R> schema, const R& record, std::string_view firmware,
               const schema::CleanContext& context) {
	return make_clean_document(kind, firmware, sch::encode(schema, record, &context));
}

template <typename R>
std::expected<sch::Loaded<R>, sch::LoadError> read_document(const Value& root, std::string_view kind,
                                                            sch::Schema<R> schema, const CodecPlugins& plugins) {
	// A decode takes each plugin node's own tick magnitude; the context's is for writing.
	const schema::CleanContext context{&plugins, 0};
	return read_clean_document(root, kind, schema, &context);
}

} // namespace

bool is_clean_document(const Value& root) {
	return root.isMap() && root.find(kCleanHeaderKey) != nullptr;
}

Value encode_clean(const SongDocument& song, std::string_view firmware, const CodecPlugins& plugins) {
	const schema::CleanContext context{&plugins, song.transport.input_tick_magnitude()};
	return document(kSongKind, schema::kSongSchema, song, firmware, context);
}

std::expected<sch::Loaded<SongDocument>, sch::LoadError> decode_clean(const Value& root, const CodecPlugins& plugins) {
	auto loaded = read_document(root, kSongKind, schema::kSongSchema, plugins);
	if (loaded) {
		// Each note's fields are read alone; a row holds them as the firmware's reader would make it.
		for (auto& [id, clip] : loaded->value.clips) {
			for (DocNoteRow& row : clip.note_rows) {
				normalise_notes(row.notes);
			}
		}
	}
	return loaded;
}

PresetDocument extract_preset(const SongDocument& song, uint32_t output_id) {
	PresetDocument preset;
	const auto entry = std::ranges::find(song.output_order, output_id, &SongDocument::OutputEntry::id);
	if (entry == song.output_order.end()) {
		return preset;
	}
	preset.output_order.push_back(*entry);
	preset.outputs.emplace(output_id, song.outputs.at(output_id));
	std::set<uint32_t> drums;
	for (const SongDocument::DrumEntry& drum : entry->drums) {
		preset.drums.emplace(drum.id, song.drums.at(drum.id));
		drums.insert(drum.id);
	}
	const auto own = [&](const Mapping& mapping) {
		return std::visit(
		    Overloaded{
		        [&](const OwnerParamTarget& target) {
			        return (target.owner.kind == ControlsAddress::Kind::OUTPUT && target.owner.id == output_id)
			               || (target.owner.kind == ControlsAddress::Kind::DRUM && drums.contains(target.owner.id));
		        },
		        [](const ClipMuteTarget& /*target*/) { return false; },
		        [&](const DrumMuteTarget& target) { return drums.contains(target.drum_id); },
		        [](const SectionLaunchTarget& /*target*/) { return false; },
		        [&](const TrackInputTarget& target) { return target.output_id == output_id; },
		        [&](const LaneInputTarget& target) { return drums.contains(target.drum_id); },
		    },
		    mapping.target);
	};
	for (const Mapping& mapping : song.mappings.entries()) {
		if (own(mapping)) {
			preset.mappings.restore(mapping);
		}
	}
	return preset;
}

Value encode_preset_clean(const PresetDocument& preset, int32_t tick_magnitude, std::string_view firmware,
                          const CodecPlugins& plugins) {
	const schema::CleanContext context{&plugins, tick_magnitude};
	return document(kPresetKind, schema::kPresetSchema, preset, firmware, context);
}

std::expected<sch::Loaded<PresetDocument>, sch::LoadError> decode_preset_clean(const Value& root,
                                                                               const CodecPlugins& plugins) {
	return read_document(root, kPresetKind, schema::kPresetSchema, plugins);
}

} // namespace deluge::project
