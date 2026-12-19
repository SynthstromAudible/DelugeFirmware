#include "project/clean_codec.h"

#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clean_header.h"
#include "project/controller_mapping.h"
#include "project/doc_note_row.h"
#include "project/document.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/note_codec.h"
#include "project/param_address.h"
#include "project/param_automation.h"

#include "project/preset_document.h"
#include "project/schema/plugin_nodes.h"
#include "project/schema/song_schema.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/writer.h"
#include "serialization/value.h"

import std.compat;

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
void document(sch::Writer& out, std::string_view kind, sch::Schema<R> schema, const R& record,
              std::string_view firmware, const schema::CleanContext& context) {
	write_clean_document(out, kind, firmware, [&](sch::Writer& body) { sch::encode(schema, record, body, context); });
}

template <typename R>
std::expected<sch::Loaded<R>, sch::LoadError> read_document(sch::Reader& in, std::string_view kind,
                                                            sch::Schema<R> schema, const CodecPlugins& plugins) {
	// A decode takes each plugin node's own tick magnitude; the context's is for writing.
	const schema::CleanContext context{.plugins = &plugins, .tick_magnitude = 0};
	const DefaultWriteScope scope{LaneWrite::Load};
	return read_clean_document(in, kind, schema, sch::WalkContext{context});
}

/// The tree @p write writes.
template <typename Write>
Value tree_of(Write write) {
	sch::ValueWriter out;
	write(out);
	return std::move(out).take();
}

} // namespace

bool is_clean_document(const Value& root) {
	return root.is_map() && root.find(kCleanHeaderKey) != nullptr;
}

void encode_clean(sch::Writer& out, const SongDocument& song, std::string_view firmware, const CodecPlugins& plugins) {
	const schema::CleanContext context{.plugins = &plugins, .tick_magnitude = song.transport.input_tick_magnitude()};
	document(out, kSongKind, schema::kSongSchema, song, firmware, context);
}

Value encode_clean(const SongDocument& song, std::string_view firmware, const CodecPlugins& plugins) {
	return tree_of([&](sch::Writer& out) { encode_clean(out, song, firmware, plugins); });
}

std::expected<sch::Loaded<SongDocument>, sch::LoadError> decode_clean(sch::Reader& in, const CodecPlugins& plugins) {
	auto loaded = read_document(in, kSongKind, schema::kSongSchema, plugins);
	if (loaded) {
		// The song's params are saved at their values; a load takes its baselines from them, as from any file
		const DefaultWriteScope scope{LaneWrite::Load};
		take_song_baselines(loaded->value);
		// Each note's fields are read alone; a row holds them as the firmware's reader would make it.
		for (auto& [id, clip] : loaded->value.clips) {
			for (DocNoteRow& row : clip.note_rows) {
				normalise_notes(row.notes);
			}
		}
	}
	return loaded;
}

std::expected<sch::Loaded<SongDocument>, sch::LoadError> decode_clean(const Value& root, const CodecPlugins& plugins) {
	sch::ValueReader in{root};
	return decode_clean(static_cast<sch::Reader&>(in), plugins);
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
	// The output's and its drums' param state: their baselines and clipless sets (a clip's sets stay in the song)
	const DefaultWriteScope scope{LaneWrite::Load}; // a preset is read out of the song as a load reads it
	const auto carry = [&](const OwnerId& owner) {
		if (const DocParamManager* set = song.backed_params.find(owner, std::nullopt)) {
			preset.backed_params.by_owner.emplace(BackedParamKey{.owner = owner, .clip_id = std::nullopt}, *set);
		}
		if (const DocBaselines* table = song.baselines.of(owner)) {
			*preset.baselines.by_owner.write(owner) = *table;
		}
	};
	carry(OwnerId::instrument(output_id));
	for (const uint32_t drum : drums) {
		carry(OwnerId::drum(drum));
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

void encode_preset_clean(sch::Writer& out, const PresetDocument& preset, int32_t tick_magnitude,
                         std::string_view firmware, const CodecPlugins& plugins) {
	const schema::CleanContext context{.plugins = &plugins, .tick_magnitude = tick_magnitude};
	document(out, kPresetKind, schema::kPresetSchema, preset, firmware, context);
}

Value encode_preset_clean(const PresetDocument& preset, int32_t tick_magnitude, std::string_view firmware,
                          const CodecPlugins& plugins) {
	return tree_of([&](sch::Writer& out) { encode_preset_clean(out, preset, tick_magnitude, firmware, plugins); });
}

std::expected<sch::Loaded<PresetDocument>, sch::LoadError> decode_preset_clean(sch::Reader& in,
                                                                               const CodecPlugins& plugins) {
	return read_document(in, kPresetKind, schema::kPresetSchema, plugins);
}

std::expected<sch::Loaded<PresetDocument>, sch::LoadError> decode_preset_clean(const Value& root,
                                                                               const CodecPlugins& plugins) {
	sch::ValueReader in{root};
	return decode_preset_clean(static_cast<sch::Reader&>(in), plugins);
}

} // namespace deluge::project
