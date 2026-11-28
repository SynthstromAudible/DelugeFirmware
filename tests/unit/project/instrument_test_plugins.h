#pragma once

// The instrument codec the model tests give the model: the Deluge instrument's, as the app's is.

#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "project/instrument_slot.h"
#include "serialization/tree.h"

#include <utility>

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

} // namespace detail

/// @brief The instrument codec built on the Deluge instrument.
/// @return An InstrumentCodec whose decode and encode go through the instrument's codec.
inline InstrumentCodec test_instrument_codec() {
	return InstrumentCodec{.decode = &detail::decode_instrument, .encode = &detail::encode_instrument};
}

} // namespace deluge::project::test
