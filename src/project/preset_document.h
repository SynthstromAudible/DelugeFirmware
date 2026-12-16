#pragma once

/// @file
/// @brief A preset: one output as a song holds it, its drums, and the mappings that belong to it.

#include "project/codec.h"
#include "project/controller_mapping.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"
#include "project/document.h"
#include "project/mapping_table.h"
#include "serialization/schema/extras.h"
#include "serialization/value.h"

#include <cstdint>
#include <expected>
#include <map>
#include <vector>

namespace deluge::project {

/// @brief One output as a song holds it (a synth, a kit, a MIDI or CV output, an audio track), with a kit's drums and
/// the learned bindings whose targets are its own.
struct PresetDocument {
	std::vector<SongDocument::OutputEntry> output_order; ///< the one output's entry
	std::map<uint32_t, DocOutput> outputs;
	std::map<uint32_t, DocDrum> drums;
	MappingTable mappings;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const PresetDocument&) const = default;
};

/// @brief A synth, kit or MIDI preset file read into the model, as the firmware's reader takes it: its output, a kit's
/// drums with ids minted from 1, and the learned bindings it holds.
/// @param root The parsed document: a Map holding `sound` (or the older `synth`), `kit` or `midi`.
/// @param plugins Decode the instrument's state and the effect chains.
/// @param tick_magnitude The tick magnitude of the song the preset loads into: synced values are stored relative to it.
/// @return The preset, or MISSING_PRESET when the root holds none of the three.
[[nodiscard]] std::expected<PresetDocument, LoadError>
decode_preset(const serialization::Value& root, const CodecPlugins& plugins, int32_t tick_magnitude);

} // namespace deluge::project
