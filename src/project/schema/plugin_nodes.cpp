#include "project/schema/plugin_nodes.h"

#include "plugin/types/plugin_id.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/plugin_node.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std;

namespace deluge::project::schema {
namespace {

/// What reading a node at @p version through @p entries made of it, with a node of an older version read by
/// @p older (its version-1 element decode, over the node's parsed form) instead of kept. A newer version is kept.
template <typename Older>
std::expected<sch::PluginOutcome, sch::LoadError>
read_node(sch::Reader& in, uint32_t version, sch::EntriesReader entries, Older older, sch::WalkContext& walk) {
	std::expected<sch::PluginOutcome, sch::LoadError> outcome = sch::read_plugin_node(in, version, entries, walk);
	const auto* kept = outcome ? std::get_if<sch::PluginKept>(&*outcome) : nullptr;
	if (kept == nullptr) {
		return outcome;
	}
	const std::optional<sch::PluginNode> parsed = sch::read_plugin_node(kept->node);
	if (!parsed || parsed->version >= version) {
		return outcome;
	}
	older(*parsed);
	return sch::PluginDecoded{};
}

std::expected<sch::PluginOutcome, sch::LoadError> read_chain(FxChain& chain, ChainHome home, sch::Reader& in,
                                                             const CleanContext& context, sch::WalkContext& walk) {
	if (in.peek() == sch::Token::None) {
		(void)in.value();
		chain = FxChain{};
		return sch::PluginDecoded{};
	}
	const ChainCodec& codec = context.plugins->chains;
	if (codec.read_entries == nullptr || codec.decode == nullptr) {
		return sch::PluginKept{in.value()};
	}
	return read_node(
	    in, kChainStateVersion,
	    [&](sch::Reader& entries, int32_t tick_magnitude) -> std::expected<void, sch::LoadError> {
		    std::expected<FxChain, sch::LoadError> read = codec.read_entries(entries, home, tick_magnitude, walk);
		    if (!read) {
			    return std::unexpected(std::move(read.error()));
		    }
		    chain = std::move(*read);
		    return {};
	    },
	    [&](const sch::PluginNode& node) { chain = codec.decode(*node.entries, home, node.tick_magnitude); }, walk);
}

} // namespace

bool instrument_has_state(const InstrumentSlot& slot) {
	return slot.state.has_value();
}

bool instrument_ready(const InstrumentSlot& slot) {
	return !slot.plugin.empty();
}

bool chain_has_state(const FxChain& chain) {
	return chain.effects.has_value();
}

void write_chain(const FxChain& chain, sch::Writer& out, const CleanContext& context) {
	const ChainCodec& codec = context.plugins->chains;
	if (codec.write_entries == nullptr || !chain.effects.has_value()) {
		out.null();
		return;
	}
	sch::write_plugin_node(out, kChainStateVersion, context.tick_magnitude,
	                       [&](sch::Writer& entries) { codec.write_entries(chain, entries, context.tick_magnitude); });
}

void write_instrument_state(const InstrumentSlot& slot, sch::Writer& out, const CleanContext& context) {
	const InstrumentCodec& codec = context.plugins->instruments;
	if (codec.write_entries == nullptr || !slot.state.has_value()) {
		out.null();
		return;
	}
	sch::write_plugin_node(out, kInstrumentStateVersion, slot.tick_magnitude, [&](sch::Writer& entries) {
		codec.write_entries(slot.state, entries, slot.tick_magnitude);
	});
}

std::expected<sch::PluginOutcome, sch::LoadError>
read_instrument_state(InstrumentSlot& slot, sch::Reader& in, const CleanContext& context, sch::WalkContext& walk) {
	if (in.peek() == sch::Token::None) {
		(void)in.value();
		slot.state = {};
		return sch::PluginDecoded{};
	}
	const InstrumentCodec& codec = context.plugins->instruments;
	if (slot.plugin != plugin::kDelugeInstrument.name || codec.read_entries == nullptr || codec.decode == nullptr) {
		return sch::PluginKept{in.value()};
	}
	return read_node(
	    in, kInstrumentStateVersion,
	    [&](sch::Reader& entries, int32_t tick_magnitude) -> std::expected<void, sch::LoadError> {
		    std::expected<plugin::StateHandle, sch::LoadError> read = codec.read_entries(entries, tick_magnitude, walk);
		    if (!read) {
			    return std::unexpected(std::move(read.error()));
		    }
		    slot.tick_magnitude = tick_magnitude;
		    slot.state = std::move(*read);
		    return {};
	    },
	    [&](const sch::PluginNode& node) {
		    slot.tick_magnitude = node.tick_magnitude;
		    slot.state = codec.decode(*node.entries, slot.tick_magnitude, kInstrumentStateFirmware);
	    },
	    walk);
}

std::expected<sch::PluginOutcome, sch::LoadError>
read_track_chain(FxChain& chain, sch::Reader& in, const CleanContext& context, sch::WalkContext& walk) {
	return read_chain(chain, ChainHome::TRACK, in, context, walk);
}

std::expected<sch::PluginOutcome, sch::LoadError>
read_master_chain(FxChain& chain, sch::Reader& in, const CleanContext& context, sch::WalkContext& walk) {
	return read_chain(chain, ChainHome::MASTER, in, context, walk);
}

} // namespace deluge::project::schema
