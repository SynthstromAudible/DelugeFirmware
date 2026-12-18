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

#include "model/project_bridge/chain_bridge.h"

#include "base/panic.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "model/fx/effects_owner.h"
#include "model/lane_owner.h"
#include "model/mod_controllable/delay_type.h"

#include "effects/chain.h"
#include "effects/codec.h"
#include "effects/plugin.h"
#include "effects/schema.h"
#include "model/fx/effects_binding.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "plugin/plugin.h"
#include "plugin/state_handle.h"
#include "plugin/types/sync.h"
#include "processing/audio_output.h"
#include "project/chain_writer.h"
#include "project/fx_chain.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/tree.h"
#include "serialization/value.h"
#include "util/misc.h"
import std.compat;

namespace deluge::bridge {

using deluge::project::ChainAddress;
using deluge::project::ChainHome;
using deluge::project::FxChain;
using deluge::project::FxSlot;

namespace {

deluge::effects::Home homeOf(ChainHome home) {
	return home == ChainHome::MASTER ? deluge::effects::Home::Master : deluge::effects::Home::Track;
}

// The model holds the view as indexes of the effects' view words, which name the app's enums in order.
static_assert(util::to_underlying(ModFXParam::Depth) == 0 && util::to_underlying(ModFXParam::Feedback) == 1
              && util::to_underlying(ModFXParam::Offset) == 2 && kNumModFXParams == 3);
static_assert(util::to_underlying(FilterType::Lpf) == 0 && util::to_underlying(FilterType::Hpf) == 1
              && util::to_underlying(FilterType::Eq) == 2 && kNumFilterTypes == 3);

/// A chain of @p home whose effects are @p states and whose knobs edit @p view.
FxChain chainFrom(deluge::effects::EffectStates states, ChainHome home, deluge::effects::ChainView view) {
	FxChain chain{.reverb_return = deluge::effects::reverb_return(homeOf(home)),
	              .effects = deluge::plugin::StateHandle::of<deluge::effects::DelugeEffects>(std::move(states)),
	              .mod_fx_param = view.mod_fx_param,
	              .filter_type = view.filter_type};
	for (std::string_view effect : deluge::effects::chain_effects(homeOf(home))) {
		chain.slots.push_back(FxSlot{.effect = std::string(effect)});
	}
	return chain;
}

/// An owner element's effects, read onto a new owner's as a load reads them: they follow the song of @p tick_magnitude
/// (the delay's and sidechain's sync), and a file that leaves those out keeps them.
FxChain decodeChain(const deluge::serialization::Value& element, ChainHome home, int32_t tick_magnitude) {
	deluge::effects::EffectStates states = deluge::effects::with_song_defaults(
	    deluge::effects::EffectStates{}, deluge::model::songDefaults(tick_magnitude));
	deluge::effects::decode(element, states, {.input_tick_magnitude = tick_magnitude});
	return chainFrom(std::move(states), home, deluge::effects::read_view(element));
}

void encodeChain(const FxChain& chain, deluge::serialization::Value& element, int32_t tick_magnitude) {
	const deluge::effects::EffectStates* states = chain.effects.as<deluge::effects::DelugeEffects>();
	if (states == nullptr) {
		// Every chain record is made by binding its owner, which gives it the owner's effects: one without them would
		// save an owner element with no effects.
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E470");
		}
		return;
	}
	const deluge::effects::Home home =
	    chain.reverb_return ? deluge::effects::Home::Master : deluge::effects::Home::Track;
	deluge::effects::write_chain(
	    deluge::effects::encode_chain(*states, home, {.input_tick_magnitude = tick_magnitude}),
	    deluge::effects::view_value({.mod_fx_param = chain.mod_fx_param, .filter_type = chain.filter_type}), element);
}

/// A chain's node entries, read onto a new owner's effects as decodeChain reads an element.
std::expected<FxChain, deluge::serialization::schema::LoadError>
readChainEntries(deluge::serialization::schema::Reader& in, ChainHome home, int32_t tick_magnitude,
                 deluge::serialization::schema::WalkContext& walk) {
	const deluge::effects::ChainNode onto{
	    .states = deluge::effects::with_song_defaults(deluge::effects::EffectStates{},
		                                              deluge::model::songDefaults(tick_magnitude)),
	    .view = {}};
	auto read = deluge::effects::read_chain_node(in, onto, {.input_tick_magnitude = tick_magnitude}, walk);
	if (!read) {
		return std::unexpected(std::move(read.error()));
	}
	return chainFrom(std::move(read->states), home, read->view);
}

void writeChainEntries(const FxChain& chain, deluge::serialization::schema::Writer& out, int32_t tick_magnitude) {
	const deluge::effects::EffectStates* states = chain.effects.as<deluge::effects::DelugeEffects>();
	if (states == nullptr) {
		// As encodeChain: every chain record holds its owner's effects.
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E470");
		}
		out.begin_record();
		out.end_record();
		return;
	}
	deluge::effects::write_chain_node(
	    {.states = *states, .view = {.mod_fx_param = chain.mod_fx_param, .filter_type = chain.filter_type}}, out,
	    {.input_tick_magnitude = tick_magnitude});
}

/// The output's own effects, when it runs a host chain (a kit, an audio track).
[[nodiscard]] std::optional<deluge::model::EffectsOwner> ownerOf(::Output& output) {
	switch (output.type) {
	case OutputType::KIT:
		return static_cast<::Kit&>(output).effectsOwner();
	case OutputType::AUDIO:
		return static_cast<::AudioOutput&>(output).effectsOwner();
	default:
		return std::nullopt;
	}
}

template <class F>
void forEachOutput(::Song& song, F&& f) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		f(*output);
	}
	for (Output* sleeping = song.live.media.first_hibernating_instrument; sleeping != nullptr;
	     sleeping = sleeping->next) {
		f(*sleeping);
	}
}

} // namespace

const deluge::project::ChainCodec& chainCodec() {
	static const deluge::project::ChainCodec codec{.decode = &decodeChain,
	                                               .encode = &encodeChain,
	                                               .write_entries = &writeChainEntries,
	                                               .read_entries = &readChainEntries};
	return codec;
}

std::optional<deluge::model::EffectsOwner> chainAt(ChainAddress address, ::Song& song) {
	if (address.kind == ChainAddress::Kind::SONG) {
		return song.live.master_channel.effectsOwner();
	}
	std::optional<deluge::model::EffectsOwner> found;
	forEachOutput(song, [&](::Output& output) {
		if (!found && output.id() == address.id) {
			found = ownerOf(output);
		}
	});
	return found;
}

deluge::model::LaneOwner chain_owner_at(ChainAddress address, ::Song& song) {
	if (address.kind == ChainAddress::Kind::SONG) {
		return &song.live.master_channel;
	}
	deluge::model::LaneOwner found;
	forEachOutput(song, [&](::Output& output) {
		if (deluge::model::is_none(found) && output.id() == address.id && ownerOf(output)) {
			found = deluge::model::owner_of(output);
		}
	});
	return found;
}

std::optional<ChainAddress> chainAddressOf(deluge::model::EffectsOwner owner, ::Song& song) {
	// The chain the owner plays names it: the master's, or the one an output's record of this song holds (an owner of
	// another song plays that song's record, and gets nothing here).
	if (owner.view == nullptr || owner.view->model() != &song.project || owner.view->bound() == nullptr) {
		return std::nullopt;
	}
	const ChainAddress address = owner.view->address();
	if (address.kind == ChainAddress::Kind::SONG) {
		return address;
	}
	// An output out of the song's lists (one an undo holds for its redo) plays its record but is not one of the
	// song's owners: a gesture on it goes to its own settings (bridge::applyEffectSetting).
	const std::optional<deluge::model::EffectsOwner> found = chainAt(address, song);
	return found && found->core == owner.core ? std::optional{address} : std::nullopt;
}

void adoptChainState(deluge::model::EffectsOwner owner, deluge::project::Song& model, ChainAddress address,
                     ChainHome home) {
	if (owner.view->model() == &model && owner.view->address() == address) {
		return;
	}
	{
		std::optional<deluge::project::ChainWriter> writer = model.writeChain(address);
		if (!writer) {
			return;
		}
		FxChain& chain = writer->chain();
		chain.slots.clear();
		for (std::string_view effect : deluge::effects::chain_effects(homeOf(home))) {
			chain.slots.push_back(FxSlot{.effect = std::string(effect)});
		}
		chain.reverb_return = deluge::effects::reverb_return(homeOf(home));
	}
	deluge::model::bindChain(owner, model, address);
}

void recordOutputChain(::Output& output, ::Song& song) {
	const std::optional<deluge::model::EffectsOwner> owner = ownerOf(output);
	if (!owner || !output.id()) {
		return;
	}
	if (output.model() != &song.project || output.doc() == nullptr) {
		return;
	}
	if (!output.doc()->effects) {
		output.writeDoc()->effects.write().emplace();
	}
	adoptChainState(*owner, song.project, ChainAddress{.kind = ChainAddress::Kind::OUTPUT, .id = *output.id()},
	                ChainHome::TRACK);
}

void auditEffectWrite(const deluge::effects::EffectStates& before, deluge::effects::Home home, std::string_view path,
                      const deluge::serialization::Value& value, int32_t tick_magnitude,
                      const deluge::effects::EffectStates& got) {
	TypedWriteAudit& audit = typedWriteAudit();
	const std::optional<std::string_view> effect = deluge::effects::effect_of_setting(path);
	if (!typedWriteAuditOn() || !effect) {
		return;
	}
	const deluge::plugin::CodecContext context{.input_tick_magnitude = tick_magnitude};
	deluge::serialization::Value leaf = value;
	if (path.ends_with("/syncLevel")) {
		const int32_t level = deluge::serialization::int_of(&value).value_or(0);
		leaf = deluge::serialization::Value::make_integer(deluge::plugin::sync_level_to_file(level, tick_magnitude));
	}
	deluge::effects::EffectStates treeWay = before;
	for (deluge::effects::SlotEntries& slot : deluge::effects::encode_chain(before, home, context)) {
		if (slot.effect == *effect) {
			deluge::effects::decode_slot(*effect, withLeaf(slot.entries, path, leaf), treeWay, context);
		}
	}
	audit.writes++;
	// A value the file cannot hold differs only where the file cannot tell: both encode alike.
	if (treeWay == got || deluge::effects::encode(got, context) == deluge::effects::encode(treeWay, context)) {
		return;
	}
	audit.mismatches++;
	if (audit.first.empty()) {
		audit.first = std::string(path) + "=" + value.str() + ": "
		              + deluge::serialization::first_difference(deluge::effects::encode(got, context),
		                                                        deluge::effects::encode(treeWay, context));
	}
}

std::optional<deluge::model::EffectsOwner> chainOwnerOf(::Output& output) {
	return ownerOf(output);
}

} // namespace deluge::bridge
