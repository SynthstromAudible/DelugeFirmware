#pragma once

// The effect states the effects specs share: a state with every setting away from its default, and the printers a
// failing comparison uses.

#include "effects/codec.h"
#include "effects/state.h"
#include "effects/words.h"
#include "plugin/plugin.h"
#include "plugin/types/sync.h"
#include "support/printers/effect_states_printer.h"

#include <ostream>

namespace deluge::effects::testing {

/// The context of a song at input tick magnitude 1.
inline constexpr plugin::CodecContext kAtOne{.input_tick_magnitude = 1};

/// Every effect setting away from its default.
inline EffectStates busy() {
	EffectStates s;
	s.filter = {.lpf_mode = LpfMode::SvfNotch, .hpf_mode = HpfMode::SvfBand, .route = FilterRoute::Parallel};
	s.saturation.clipping_amount = 3;
	s.mod_fx.type = ModFxType::Grain;
	s.delay = {.ping_pong = false,
	           .type = DelayType::Analog,
	           .sync_type = plugin::SyncType::Triplet,
	           .sync_level = plugin::SyncLevel::Eighth};
	s.stutter = {.use_song_stutter = true, .quantized = false, .reversed = true, .ping_pong = true};
	s.compressor = {.attack = 1 << 24,
	                .release = 2 << 24,
	                .threshold = 3 << 24,
	                .ratio = 4 << 24,
	                .sidechain_hpf = 5 << 24,
	                .blend = 6 << 24};
	s.sidechain = {
	    .attack = 123, .release = 456, .sync_type = plugin::SyncType::Dotted, .sync_level = plugin::SyncLevel::Quarter};
	return s;
}

} // namespace deluge::effects::testing

namespace deluge::effects {
/// A delay's state, printed field by field.
inline std::ostream& operator<<(std::ostream& out, const DelayState& delay) {
	return out << "{pingPong " << delay.ping_pong << " type " << to_string(delay.type) << " syncType "
	           << static_cast<int>(delay.sync_type) << " syncLevel " << static_cast<int>(delay.sync_level) << "}";
}
} // namespace deluge::effects
