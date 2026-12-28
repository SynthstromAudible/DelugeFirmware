#pragma once

// The instrument codec the model tests give the model: the Deluge instrument's, as the app's is.

#include "chain_test_plugins.h"
#include "instruments/classic/cable_codec.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/route_key.h"
#include "instruments/classic/schema/sound.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_rules.h"
#include "plugin/state_handle.h"
#include "project/automation_codec.h"
#include "project/instrument_slot.h"
#include "project/param_automation.h"
#include "serialization/firmware_version.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/tree.h"
import deluge.serialization.value;

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace deluge::project::test {

namespace detail {

inline plugin::StateHandle decode_instrument(const serialization::Value& element, int32_t tick_magnitude,
                                             const FirmwareVersion& firmware) {
	instruments::classic::SoundState state;
	(void)instruments::classic::decode(element, state, {.input_tick_magnitude = tick_magnitude});
	instruments::classic::settle_as_written(state, serialization::firmware_of(element, firmware));
	return plugin::StateHandle::of<instruments::classic::DelugeSynth>(std::move(state));
}

inline void encode_instrument(const plugin::StateHandle& state, serialization::Value& element, int32_t tick_magnitude) {
	for (const auto& [key, value] : state.encode({.input_tick_magnitude = tick_magnitude}).entries()) {
		element.set(key, value);
	}
}

inline std::expected<plugin::StateHandle, serialization::schema::LoadError>
read_instrument_entries(serialization::schema::Reader& in, int32_t tick_magnitude,
                        serialization::schema::WalkContext& walk) {
	auto read = instruments::classic::schema::read_sound_node(
	    in, instruments::classic::with_song_defaults(instruments::classic::SoundState{}, song_defaults(tick_magnitude)),
	    {.input_tick_magnitude = tick_magnitude}, walk);
	if (!read) {
		return std::unexpected(std::move(read.error()));
	}
	return plugin::StateHandle::of<instruments::classic::DelugeSynth>(std::move(*read));
}

inline void write_instrument_entries(const plugin::StateHandle& state, serialization::schema::Writer& out,
                                     int32_t tick_magnitude) {
	const instruments::classic::SoundState* sound = state.as<instruments::classic::DelugeSynth>();
	instruments::classic::schema::write_sound_node(sound != nullptr ? *sound : instruments::classic::SoundState{}, out,
	                                               {.input_tick_magnitude = tick_magnitude});
}

/// A cable's amount, as the app's bridge reads it (cable_bridge's amountOf): a layered lane (our JSON), #5425's layered
/// string (its clip value over no baseline), or a value as the firmware has always saved it.
inline DocAutoParam amount_of(const serialization::Value& leaf, int32_t up_to) {
	if (leaf.is_map()) {
		return decode_layered_lane(leaf, up_to).value_or(DocAutoParam{});
	}
	if (const std::string* text = serialization::text_of(&leaf); text != nullptr && is_layered_string(*text)) {
		auto layered = decode_layered_string(*text, up_to);
		if (!layered) {
			return {};
		}
		DocAutoParam lane;
		lane.clip_offset = layered->clip_value;
		lane.write_nodes() = std::move(layered->nodes);
		return lane;
	}
	return decode_automation(leaf, up_to).value_or(DocAutoParam{});
}

/// Whether a cable's amount holds something, as the app's bridge judges it (cable_bridge's containsSomething).
inline bool holds_something(const serialization::Value& leaf, int32_t up_to) {
	if (leaf.is_map()) {
		return true;
	}
	const DocAutoParam amount = amount_of(leaf, up_to);
	return !amount.nodes().empty() || amount.clip_offset != 0;
}

/// The lanes of a sound's cables' depths, as the app's bridge reads them (cable_bridge's decodeCableDepths).
inline std::vector<DocCableDepth> decode_cable_depths(const serialization::Value& patchCables, int32_t up_to) {
	const std::vector<instruments::classic::CableState> cables = instruments::classic::decode_cables(
	    patchCables, [up_to](const serialization::Value& leaf) { return holds_something(leaf, up_to); });
	std::vector<DocCableDepth> lanes;
	for (const instruments::classic::CableDepthLeaf& leaf : instruments::classic::depth_leaves(cables)) {
		lanes.push_back({.depth = leaf.depth, .amount = amount_of(*leaf.amount, up_to)});
	}
	return lanes;
}

/// The cables of a sound, as the app's bridge keeps them (cable_bridge's decodeCableList).
inline std::vector<DocCable> decode_cable_list(const serialization::Value& patchCables, int32_t up_to) {
	const instruments::classic::DecodedCables decoded = instruments::classic::decode_cable_set(
	    patchCables, [up_to](const serialization::Value& leaf) { return holds_something(leaf, up_to); });
	std::vector<DocCable> cables;
	for (const instruments::classic::CableState& state : decoded.cables) {
		cables.push_back({.depth = state.depth(), .polarity = static_cast<uint8_t>(state.polarity)});
	}
	return cables;
}

} // namespace detail

/// @brief The instrument codec built on the Deluge instrument.
/// @return An InstrumentCodec whose decode and encode go through the instrument's codec.
inline InstrumentCodec test_instrument_codec() {
	return InstrumentCodec{.decode = &detail::decode_instrument,
	                       .encode = &detail::encode_instrument,
	                       .write_entries = &detail::write_instrument_entries,
	                       .read_entries = &detail::read_instrument_entries,
	                       .decode_cable_depths = &detail::decode_cable_depths,
	                       .decode_cable_list = &detail::decode_cable_list,
	                       .route_key = &instruments::classic::route_key,
	                       .route_of_key = &instruments::classic::route_of_key,
	                       .encode_cable_list = &instruments::classic::encode_cable_list,
	                       .target_is_live = &instruments::classic::target_is_live};
}

} // namespace deluge::project::test
