#include "project/schema/plugin_nodes.h"

#include "plugin/types/plugin_id.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/plugin_node.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/value.h"
#include <optional>

namespace deluge::project::schema {
namespace {

using serialization::Value;

sch::PluginRead read_chain(FxChain& chain, ChainHome home, const Value& node, const CleanContext& context,
                           sch::WalkContext& walk) {
	if (sch::is_null(node)) {
		chain = FxChain{};
		return sch::PluginRead::Decoded;
	}
	const std::optional<sch::PluginNode> parsed = sch::read_plugin_node(node);
	if (!parsed) {
		return sch::PluginRead::Bad;
	}
	if (context.plugins->chains.decode == nullptr) {
		return sch::PluginRead::Keep;
	}
	if (parsed->version != kChainStateVersion) {
		walk.note(sch::LoadNote::Kind::PluginVersionDiffers);
	}
	chain = context.plugins->chains.decode(*parsed->entries, home, parsed->tick_magnitude);
	return sch::PluginRead::Decoded;
}

} // namespace

bool instrument_has_state(const InstrumentSlot& slot) {
	return slot.state.has_value();
}

bool chain_has_state(const FxChain& chain) {
	return chain.effects.has_value();
}

void write_chain(const FxChain& chain, sch::Writer& out, const CleanContext& context) {
	if (context.plugins->chains.encode == nullptr || !chain.effects.has_value()) {
		out.null();
		return;
	}
	Value entries = Value::make_map();
	context.plugins->chains.encode(chain, entries, context.tick_magnitude);
	sch::write_plugin_node(out, kChainStateVersion, context.tick_magnitude, entries);
}

void write_instrument_state(const InstrumentSlot& slot, sch::Writer& out, const CleanContext& context) {
	if (context.plugins->instruments.encode == nullptr || !slot.state.has_value()) {
		out.null();
		return;
	}
	Value entries = Value::make_map();
	context.plugins->instruments.encode(slot.state, entries, slot.tick_magnitude);
	sch::write_plugin_node(out, kInstrumentStateVersion, slot.tick_magnitude, entries);
}

sch::PluginRead read_instrument_state(InstrumentSlot& slot, const Value& node, const CleanContext& context,
                                      sch::WalkContext& walk) {
	if (sch::is_null(node)) {
		slot.state = {};
		return sch::PluginRead::Decoded;
	}
	const std::optional<sch::PluginNode> parsed = sch::read_plugin_node(node);
	if (!parsed) {
		return sch::PluginRead::Bad;
	}
	if (slot.plugin != plugin::kDelugeInstrument.name || context.plugins->instruments.decode == nullptr) {
		return sch::PluginRead::Keep;
	}
	if (parsed->version != kInstrumentStateVersion) {
		walk.note(sch::LoadNote::Kind::PluginVersionDiffers);
	}
	slot.tick_magnitude = parsed->tick_magnitude;
	slot.state = context.plugins->instruments.decode(*parsed->entries, slot.tick_magnitude, kInstrumentStateFirmware);
	return sch::PluginRead::Decoded;
}

sch::PluginRead read_track_chain(FxChain& chain, const Value& node, const CleanContext& context,
                                 sch::WalkContext& walk) {
	return read_chain(chain, ChainHome::TRACK, node, context, walk);
}

sch::PluginRead read_master_chain(FxChain& chain, const Value& node, const CleanContext& context,
                                  sch::WalkContext& walk) {
	return read_chain(chain, ChainHome::MASTER, node, context, walk);
}

} // namespace deluge::project::schema
