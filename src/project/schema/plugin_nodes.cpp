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

std::expected<sch::PluginOutcome, sch::LoadError> read_chain(FxChain& chain, ChainHome home, sch::Reader& in,
                                                             const CleanContext& context, sch::WalkContext& walk) {
	if (in.peek() == sch::Token::None) {
		(void)in.value();
		chain = FxChain{};
		return sch::PluginDecoded{};
	}
	const ChainCodec& codec = context.plugins->chains;
	if (codec.read_entries == nullptr) {
		return sch::PluginKept{in.value()};
	}
	return sch::read_plugin_node(
	    in, kChainStateVersion,
	    [&](sch::Reader& entries, int32_t tick_magnitude) -> std::expected<void, sch::LoadError> {
		    std::expected<FxChain, sch::LoadError> read = codec.read_entries(entries, home, tick_magnitude, walk);
		    if (!read) {
			    return std::unexpected(std::move(read.error()));
		    }
		    chain = std::move(*read);
		    return {};
	    },
	    walk);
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
	// Only the Deluge instrument's state is written as its node; another plugin's is kept, never made by this codec.
	if (codec.write_entries == nullptr || !slot.state.has_value() || slot.plugin != plugin::kDelugeInstrument.name) {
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
	if (slot.plugin != plugin::kDelugeInstrument.name || codec.read_entries == nullptr) {
		return sch::PluginKept{in.value()};
	}
	return sch::read_plugin_node(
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
