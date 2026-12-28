#pragma once

// The chain codec the model tests give the model: the effects library's, as the app's is.

#include "effects/chain.h"
#include "effects/codec.h"
#include "effects/plugin.h"
#include "effects/schema/chain_node.h"
#include "effects/state.h"
#include "plugin/state_handle.h"
#include "plugin/types/sync.h"
#include "project/fx_chain.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::project::test {

namespace detail {

/// The settings that follow the song set at @p tick_magnitude, as the firmware's song defaults make them: the delay's
/// and the sidechain's sync levels (the sidechain's other settings at their state's defaults).
inline effects::SongDefaults song_defaults(int32_t tick_magnitude) {
	effects::SidechainState sidechain;
	sidechain.sync_level = static_cast<plugin::SyncLevel>(7 - tick_magnitude);
	return {.delay_sync_level = static_cast<plugin::SyncLevel>(8 - tick_magnitude), .sidechain = sidechain};
}

inline effects::Home home_of(ChainHome home) {
	return home == ChainHome::MASTER ? effects::Home::Master : effects::Home::Track;
}

inline FxChain decode_chain(const serialization::Value& element, ChainHome home, int32_t tick_magnitude) {
	effects::EffectStates states;
	effects::decode(element, states, {.input_tick_magnitude = tick_magnitude});
	const effects::ChainView view = effects::read_view(element);
	FxChain chain{.reverb_return = effects::reverb_return(home_of(home)),
	              .effects = plugin::StateHandle::of<effects::DelugeEffects>(std::move(states)),
	              .mod_fx_param = view.mod_fx_param,
	              .filter_type = view.filter_type};
	for (std::string_view effect : effects::chain_effects(home_of(home))) {
		chain.slots.push_back({.effect = std::string(effect)});
	}
	return chain;
}

inline void encode_chain(const FxChain& chain, serialization::Value& element, int32_t tick_magnitude) {
	const effects::EffectStates* states = chain.effects.as<effects::DelugeEffects>();
	if (states == nullptr) {
		return;
	}
	const effects::Home home = chain.reverb_return ? effects::Home::Master : effects::Home::Track;
	effects::write_chain(effects::encode_chain(*states, home, {.input_tick_magnitude = tick_magnitude}),
	                     effects::view_value({.mod_fx_param = chain.mod_fx_param, .filter_type = chain.filter_type}),
	                     element);
}

inline std::expected<FxChain, serialization::schema::LoadError>
read_chain_entries(serialization::schema::Reader& in, ChainHome home, int32_t tick_magnitude,
                   serialization::schema::WalkContext& walk) {
	const effects::ChainNode onto{
	    .states = effects::with_song_defaults(effects::EffectStates{}, song_defaults(tick_magnitude)), .view = {}};
	auto read = effects::schema::read_chain_node(in, onto, {.input_tick_magnitude = tick_magnitude}, walk);
	if (!read) {
		return std::unexpected(std::move(read.error()));
	}
	FxChain chain{.reverb_return = effects::reverb_return(home_of(home)),
	              .effects = plugin::StateHandle::of<effects::DelugeEffects>(std::move(read->states)),
	              .mod_fx_param = read->view.mod_fx_param,
	              .filter_type = read->view.filter_type};
	for (std::string_view effect : effects::chain_effects(home_of(home))) {
		chain.slots.push_back({.effect = std::string(effect)});
	}
	return chain;
}

inline void write_chain_entries(const FxChain& chain, serialization::schema::Writer& out, int32_t tick_magnitude) {
	const effects::EffectStates* states = chain.effects.as<effects::DelugeEffects>();
	effects::schema::write_chain_node({.states = states != nullptr ? *states : effects::EffectStates{},
	                                   .view = {.mod_fx_param = chain.mod_fx_param, .filter_type = chain.filter_type}},
	                                  out, {.input_tick_magnitude = tick_magnitude});
}

} // namespace detail

/// @brief The chain codec built on the effects library.
/// @return A ChainCodec whose decode and encode go through the effects library's chain codec.
inline ChainCodec test_chain_codec() {
	return ChainCodec{.decode = &detail::decode_chain,
	                  .encode = &detail::encode_chain,
	                  .write_entries = &detail::write_chain_entries,
	                  .read_entries = &detail::read_chain_entries};
}

} // namespace deluge::project::test
