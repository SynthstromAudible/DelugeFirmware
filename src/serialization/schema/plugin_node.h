#pragma once

/// @file
/// @brief A plugin node: a plugin's state as its plugin's codec writes it, with the version of that form and the tick
/// magnitude its sync values are relative to: `{"version": n, "tickMagnitude": m, "entries": {…}}`.

#include "serialization/schema/descriptor.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;

import std.compat;

namespace deluge::serialization::schema {

inline constexpr std::string_view kVersionKey = "version";
inline constexpr std::string_view kTickMagnitudeKey = "tickMagnitude";
inline constexpr std::string_view kEntriesKey = "entries";

/// @brief A plugin node read from a document.
struct PluginNode {
	uint32_t version;
	int32_t tick_magnitude;
	const Value* entries; ///< a Map, inside the node it was read from
};

/// @brief Write a plugin node.
/// @param out            Where to write it.
/// @param version        The version of the entries' form.
/// @param tick_magnitude The tick magnitude the entries' sync values are relative to.
/// @param entries        The plugin's state as its codec wrote it.
void write_plugin_node(Writer& out, uint32_t version, int32_t tick_magnitude, const Value& entries);

/// @brief Write a plugin node whose entries @p entries writes, in stream.
/// @param out            Where to write it.
/// @param version        The version of the entries' form.
/// @param tick_magnitude The tick magnitude the entries' sync values are relative to.
/// @param entries        Writes the entries' record to the writer it is handed.
void write_plugin_node(Writer& out, uint32_t version, int32_t tick_magnitude, FunctionRef<void(Writer&)> entries);

/// @brief What reads a plugin node's entries in stream: the reader is on the entries' record, the int32_t is the
/// node's tick magnitude.
using EntriesReader = FunctionRef<std::expected<void, LoadError>(Reader&, int32_t)>;

/// @brief Read the plugin node @p in is on, in stream, consuming it whole. Its keys are read in their order: entries
/// that come once the version and tick magnitude are read are read in stream; entries before them are held and read
/// once both are. A key the node does not know is dropped (UnknownKeyDropped).
/// @param in      The reader, on the node; \c null is the caller's to handle first.
/// @param version The version of the entries' form its plugin reads.
/// @param entries Reads the entries.
/// @param walk    The walk, at the node.
/// @return PluginDecoded once @p entries read them; PluginKept with the node rebuilt whole, keys in the document's
///         order, for a node of another version (PluginVersionDiffers); BadPluginState for a node that is not a
///         record, or lacks a whole-number version or tick magnitude, or a record of entries; @p entries' error.
[[nodiscard]] std::expected<PluginOutcome, LoadError> read_plugin_node(Reader& in, uint32_t version,
                                                                       EntriesReader entries, WalkContext& walk);

/// @brief Read @p node as a plugin node.
/// @param node A value read from a document.
/// @return The node; nullopt unless it is a Map with a whole-number version and tick magnitude and a Map of entries.
[[nodiscard]] std::optional<PluginNode> read_plugin_node(const Value& node);

/// @brief Whether @p node is `null`.
/// @param node A value read from a document.
/// @return True for the literal `null`.
[[nodiscard]] bool is_null(const Value& node);

} // namespace deluge::serialization::schema
