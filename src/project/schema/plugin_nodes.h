#pragma once

/// @file
/// @brief The plugin nodes of the model's records: an instrument slot's state and a chain, each written by its
/// plugin's codec as it writes a legacy element today, inside a versioned node (serialization/schema/plugin_node.h).

#include "project/controller_mapping.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;

/// @brief The walk's caller context for the model's schemas.
struct CleanContext {
	const CodecPlugins* plugins;
	/// The song's input tick magnitude: the sync values of a chain's entries are relative to it.
	int32_t tick_magnitude;
};

/// The node version the instrument's entries are written in: the classic sound's schema
/// (instruments/classic/schema/sound.h). A node of another version (1, the sound element's form, which only the gates
/// wrote) is kept whole.
inline constexpr uint32_t kInstrumentStateVersion = 2;
/// The node version a chain's entries are written in: the chain node's schema (effects/schema/chain_node.h). A node of
/// another version (1, the owner element's form, which only the gates wrote) is kept whole.
inline constexpr uint32_t kChainStateVersion = 2;

/// @brief Whether an instrument slot holds a state of its own.
/// @param slot The slot.
/// @return True when its state handle holds one.
[[nodiscard]] bool instrument_has_state(const InstrumentSlot& slot);
/// @brief Write an instrument slot's state as a node, through the registered instrument codec; `null` for a slot
///        without one, a slot another plugin plays (its node is kept, not made here), or with no codec registered.
/// @param slot    The slot.
/// @param out     Where to write.
/// @param context The codecs and the song's tick magnitude.
void write_instrument_state(const InstrumentSlot& slot, sch::Writer& out, const CleanContext& context);
/// @brief Read an instrument slot's state from its node, in stream: decoded when the slot's plugin is the Deluge
///        instrument and its codec is registered, kept otherwise, or when its version is not the one this firmware
///        writes. The slot's plugin id is read first: the state waits for it (instrument_ready).
/// @param slot    The slot.
/// @param in      The reader, on the node or `null`.
/// @param context The codecs.
/// @param walk    The walk, which notes a node version that differs.
/// @return What the read made of the node.
[[nodiscard]] std::expected<sch::PluginOutcome, sch::LoadError>
read_instrument_state(InstrumentSlot& slot, sch::Reader& in, const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether an instrument slot's state can be read yet: once its plugin id is.
/// @param slot The slot, as the walk makes it: an output's slot is made afresh for each output read (decoding onto a
///             song replaces its outputs), so a plugin id here is one the document named.
/// @return True when the slot names its plugin.
[[nodiscard]] bool instrument_ready(const InstrumentSlot& slot);
/// @brief Whether a chain holds a state of its own.
/// @param chain The chain.
/// @return True when its effects handle holds one. A decoded chain always does; one without is the default chain.
[[nodiscard]] bool chain_has_state(const FxChain& chain);
/// @brief Write a chain as a node, through the registered chain codec; `null` for the default chain, or with no codec
///        registered.
/// @param chain   The chain.
/// @param out     Where to write.
/// @param context The codecs and the song's tick magnitude.
void write_chain(const FxChain& chain, sch::Writer& out, const CleanContext& context);
/// @brief Read a kit's or audio track's chain from its node, in stream; `null` reads as the default chain. A node of
///        another version, or with no codec registered, is kept.
/// @param chain   The chain.
/// @param in      The reader, on the node or `null`.
/// @param context The codecs.
/// @param walk    The walk, which notes a node version that differs.
/// @return What the read made of the node.
[[nodiscard]] std::expected<sch::PluginOutcome, sch::LoadError>
read_track_chain(FxChain& chain, sch::Reader& in, const CleanContext& context, sch::WalkContext& walk);
/// @brief Read the song master's chain from its node (as read_track_chain).
/// @param chain   The chain.
/// @param in      The reader, on the node or `null`.
/// @param context The codecs.
/// @param walk    The walk, which notes a node version that differs.
/// @return What the read made of the node.
[[nodiscard]] std::expected<sch::PluginOutcome, sch::LoadError>
read_master_chain(FxChain& chain, sch::Reader& in, const CleanContext& context, sch::WalkContext& walk);

/// @brief An instrument slot's state (the member is the InstrumentSlot).
inline constexpr sch::PluginOps kInstrumentStateOps =
    sch::plugin_ops_of<&instrument_has_state, &write_instrument_state, &read_instrument_state, &instrument_ready>(
        "deluge.instrument", kInstrumentStateVersion);
/// @brief A kit's or audio track's chain (the member is the FxChain).
inline constexpr sch::PluginOps kTrackChainOps =
    sch::plugin_ops_of<&chain_has_state, &write_chain, &read_track_chain>("deluge.effects/track", kChainStateVersion);
/// @brief The song master's chain (the member is the FxChain).
inline constexpr sch::PluginOps kMasterChainOps =
    sch::plugin_ops_of<&chain_has_state, &write_chain, &read_master_chain>("deluge.effects/master", kChainStateVersion);

} // namespace deluge::project::schema
