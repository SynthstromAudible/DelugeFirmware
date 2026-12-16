#pragma once

// The instrument codec the model tests give the model: the Deluge instrument's, as the app's is.

#include "instruments/classic/cable_codec.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/sound_state.h"
#include "plugin/state_handle.h"
#include "project/automation_codec.h"
#include "project/instrument_slot.h"
#include "project/param_automation.h"
#include "serialization/firmware_version.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <cstdint>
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

/// The lanes of a sound's cables' depths, as the app's bridge reads them (cable_bridge's decodeCableDepths).
inline std::vector<DocCableDepth> decode_cable_depths(const serialization::Value& patchCables, int32_t up_to) {
	const auto lane = [up_to](const serialization::Value& leaf) {
		return decode_automation(leaf, up_to).value_or(DocAutoParam{});
	};
	const std::vector<instruments::classic::CableState> cables =
	    instruments::classic::decode_cables(patchCables, [&](const serialization::Value& leaf) {
		    const DocAutoParam amount = lane(leaf);
		    return !amount.nodes().empty() || base_value(0, amount) != 0;
	    });
	std::vector<DocCableDepth> lanes;
	for (const instruments::classic::CableDepthLeaf& leaf : instruments::classic::depth_leaves(cables)) {
		lanes.push_back({.depth = leaf.depth, .amount = lane(*leaf.amount)});
	}
	return lanes;
}

} // namespace detail

/// @brief The instrument codec built on the Deluge instrument.
/// @return An InstrumentCodec whose decode and encode go through the instrument's codec.
inline InstrumentCodec test_instrument_codec() {
	return InstrumentCodec{.decode = &detail::decode_instrument,
	                       .encode = &detail::encode_instrument,
	                       .decode_cable_depths = &detail::decode_cable_depths};
}

} // namespace deluge::project::test
