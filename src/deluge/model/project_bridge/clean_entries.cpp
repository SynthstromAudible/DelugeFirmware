/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "model/project_bridge/clean_entries.h"

#include "definitions.h"
#include "effects/chain.h"
#include "effects/plugin.h"
#include "effects/schema/chain_node.h"
#include "effects/state.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/schema/sound.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_rules.h"
#include "model/fx/effects_binding.h"
#include "model/project_bridge/chain_bridge.h"
#include "project/fx_chain.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::bridge {

std::expected<deluge::project::FxChain, deluge::serialization::schema::LoadError>
readChainEntries(deluge::serialization::schema::Reader& in, deluge::project::ChainHome home, int32_t tick_magnitude,
                 deluge::serialization::schema::WalkContext& walk) {
	const deluge::effects::ChainNode onto{
	    .states = deluge::effects::with_song_defaults(deluge::effects::EffectStates{},
		                                              deluge::model::songDefaults(tick_magnitude)),
	    .view = {}};
	auto read = deluge::effects::schema::read_chain_node(in, onto, {.input_tick_magnitude = tick_magnitude}, walk);
	if (!read) {
		return std::unexpected(std::move(read.error()));
	}
	return chainFrom(std::move(read->states), home, read->view);
}

void writeChainEntries(const deluge::project::FxChain& chain, deluge::serialization::schema::Writer& out,
                       int32_t tick_magnitude) {
	const deluge::effects::EffectStates* states = chain.effects.as<deluge::effects::DelugeEffects>();
	if (states == nullptr) {
		// As encodeChain: every chain record holds its owner's effects.
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::fail("E470"_f);
		}
		out.begin_record();
		out.end_record();
		return;
	}
	deluge::effects::schema::write_chain_node(
	    {.states = *states, .view = {.mod_fx_param = chain.mod_fx_param, .filter_type = chain.filter_type}}, out,
	    {.input_tick_magnitude = tick_magnitude});
}

std::expected<deluge::plugin::StateHandle, deluge::serialization::schema::LoadError>
readInstrumentEntries(deluge::serialization::schema::Reader& in, int32_t tick_magnitude,
                      deluge::serialization::schema::WalkContext& walk) {
	auto read = deluge::instruments::classic::schema::read_sound_node(
	    in,
	    deluge::instruments::classic::with_song_defaults(deluge::instruments::classic::SoundState{},
		                                                 deluge::model::songDefaults(tick_magnitude)),
	    {.input_tick_magnitude = tick_magnitude}, walk);
	if (!read) {
		return std::unexpected(std::move(read.error()));
	}
	return deluge::plugin::StateHandle::of<deluge::instruments::classic::DelugeSynth>(std::move(*read));
}

void writeInstrumentEntries(const deluge::plugin::StateHandle& state, deluge::serialization::schema::Writer& out,
                            int32_t tick_magnitude) {
	const deluge::instruments::classic::SoundState* sound = state.as<deluge::instruments::classic::DelugeSynth>();
	if (sound == nullptr) {
		// The Deluge instrument's slot always holds a DelugeSynth state; anything else is a bridge fault.
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::fail("E486"_f);
		}
		out.begin_record();
		out.end_record();
		return;
	}
	deluge::instruments::classic::schema::write_sound_node(*sound, out, {.input_tick_magnitude = tick_magnitude});
}

} // namespace deluge::bridge
