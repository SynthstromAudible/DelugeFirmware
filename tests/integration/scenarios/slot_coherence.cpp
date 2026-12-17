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

#include "scenarios/slot_coherence.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/params.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/words.h"
#include "model/clip/clip_array.h"
#include "model/lane_owner.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/song/song.h"

#include "effects/codec.h"
#include "effects/plugin.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/engine_params.h"
#include "instruments/classic/state_access.h"
#include "model/channel/instance_copy.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "model/topology/render_walk.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "modulation/knob.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/plugin.h"
#include "plugin/types/param.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/controller_mapping.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/mapping_table.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "serialization/tree.h"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace deluge::harness {

namespace {

using deluge::serialization::Value;

/// @p record with what @p sound's runtime still holds of it in its place: each oscillator's ranges, the DX7's patch
/// while the DX7 plays, and the effects the render plays. The rest the sound plays through its config, which the
/// snapshot check holds to the record; its routing's runtime copies the song-settings check holds to the routing's
/// record.
deluge::instruments::classic::SoundState heldBy(const ::Sound& sound, deluge::instruments::classic::SoundState record) {
	deluge::instruments::classic::sound_effects(record) = sound.renderEffects();
	for (int32_t s = 0; s < kNumSources; s++) {
		const auto id = static_cast<deluge::instruments::classic::SourceId>(s);
		record =
		    deluge::instruments::classic::with_ranges(std::move(record), id, sound.sourceResources[s].heldRanges());
	}
	if (sound.getSynthMode() == SynthMode::Dx7) {
		record = deluge::instruments::classic::with_dx7_patch(std::move(record), sound.dx7Patch.state());
	}
	return record;
}

/// Every sound of @p output: a synth's own, or a kit's sound drums.
void forEachSound(Output& output, const std::function<void(Sound&, const std::string&)>& visit) {
	if (output.type == OutputType::SYNTH) {
		visit(*static_cast<SoundInstrument*>(&output), "synth " + output.name);
	}
	else if (output.type == OutputType::KIT) {
		for (Drum* drum : static_cast<Kit*>(&output)->drums()) {
			if (drum->type == DrumType::SOUND) {
				visit(*static_cast<SoundDrum*>(drum), "kit " + output.name + " drum " + drum->name());
			}
		}
	}
}

/// Whether @p owner, which a song holds, keeps its learned knobs in the song's table alone: none outside it.
bool knobsCoherent(deluge::model::LaneOwner owner) {
	return deluge::model::effects_owner_of(owner)->knobs->loaded.empty();
}

/// The kits', audio tracks' and the song's own learned knobs checked to be the song's table's alone, and the index to
/// play the table's knobs; each break printed. How many broke.
int32_t ownControlsIncoherent(::Song& song, const char* leg, const char* label) {
	int32_t failures = 0;
	auto check = [&](deluge::model::LaneOwner owner, const std::string& name) {
		const std::optional<deluge::project::ControlsAddress> address = deluge::bridge::controlsAddressOf(owner, song);
		if (address && !knobsCoherent(owner)) {
			std::printf("SLOT-COHERENT %s leg=%s %s: controls\n", label, leg, name.c_str());
			failures++;
		}
	};
	auto visit = [&](Output& output) {
		if (output.type == OutputType::KIT || output.type == OutputType::AUDIO) {
			check(deluge::model::owner_of(output), "output " + output.name);
		}
	};
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		visit(*output);
	}
	for (Output* sleeping = song.live.media.first_hibernating_instrument; sleeping != nullptr;
	     sleeping = sleeping->next) {
		visit(*sleeping);
	}
	check(&song.live.master_channel, "song");
	if (const std::string what = knobIndexIncoherence(song); !what.empty()) {
		std::printf("SLOT-COHERENT %s leg=%s %s\n", label, leg, what.c_str());
		failures++;
	}
	return failures;
}

} // namespace

std::optional<Value> encodedSlot(::Song& song, deluge::project::SlotAddress address) {
	const deluge::project::InstrumentSlot* slot = song.project.resolveSlot(address);
	if (slot == nullptr) {
		return std::nullopt;
	}
	return slot->state.encode({.input_tick_magnitude = slot->tick_magnitude});
}

std::string soundIncoherence(::Sound& sound, ::Song& song, CoherenceChecks checks) {
	const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
	if (!address) {
		return {};
	}
	const deluge::instruments::classic::SoundState& record = sound.state();
	const deluge::project::InstrumentSlot* slot = song.project.resolveSlot(*address);
	if (slot == nullptr) {
		return "slot missing";
	}
	if (checks.runtime) {
		const deluge::instruments::classic::SoundState held = heldBy(sound, record);
		const std::string d = deluge::serialization::first_difference(deluge::instruments::classic::dump_state(held),
		                                                              deluge::instruments::classic::dump_state(record));
		if (!d.empty()) {
			return "runtime at " + d;
		}
		if (const deluge::effects::EffectStates& played = deluge::instruments::classic::sound_effects(held);
		    !(played == deluge::instruments::classic::sound_effects(record))) {
			const deluge::plugin::CodecContext context{.input_tick_magnitude = 1};
			return "runtime at effects "
			       + deluge::serialization::first_difference(
			           deluge::effects::encode(played, context),
			           deluge::effects::encode(deluge::instruments::classic::sound_effects(record), context));
		}
	}
	if (checks.bound && slot->state.as<deluge::instruments::classic::DelugeSynth>() != &record) {
		return "bound: the sound plays a copy of its slot's state";
	}
	if (checks.controls) {
		const std::optional<deluge::project::ControlsAddress> owner = deluge::bridge::controlsAddressOf(sound);
		const std::vector<deluge::project::ControllerMapping>* controls =
		    owner ? song.project.controls(*owner) : nullptr;
		if (controls == nullptr || *controls != deluge::bridge::controlsOf(sound)) {
			return "controls";
		}
		if (!knobsCoherent(&sound)) {
			return "learned knobs";
		}
	}
	if (checks.decode) {
		const deluge::plugin::CodecContext context{.input_tick_magnitude = slot->tick_magnitude};
		const auto decoded = deluge::instruments::classic::decode_onto(
		    deluge::instruments::classic::encode(record, context), record, context);
		if (!decoded) {
			return "decode refused";
		}
		if (!(deluge::instruments::classic::SoundState(*decoded) == record)) {
			return "decode at "
			       + deluge::serialization::first_difference(deluge::instruments::classic::dump_state(*decoded),
			                                                 deluge::instruments::classic::dump_state(record));
		}
	}
	if (checks.snapshot && !(sound.config() == deluge::instruments::classic::DelugeSynth::derive(record))) {
		return "config"; // the sound plays what its record derives
	}
	return {};
}

namespace {

/// Where @p owner, playing @p record, is out of step with it, or empty: it plays the record's effects and view (bound),
/// the record's effects decode to what they encode (decode), and the render's copy is what it plays.
std::string chainDifference(const deluge::model::EffectsOwner& owner, const deluge::project::FxChain& record,
                            int32_t tick_magnitude) {
	const deluge::effects::EffectStates* held = record.effects.as<deluge::effects::DelugeEffects>();
	if (owner.view->bound() != &record || held != &owner.effects()) {
		return "the owner does not play its record";
	}
	const deluge::plugin::CodecContext context{.input_tick_magnitude = tick_magnitude};
	const deluge::serialization::Value encoded = record.effects.encode(context);
	deluge::plugin::StateHandle decoded = deluge::plugin::StateHandle::of<deluge::effects::DelugeEffects>({});
	if (!decoded.decode(encoded, context)) {
		return "decode refused";
	}
	if (const std::string d = deluge::serialization::first_difference(decoded.encode(context), encoded); !d.empty()) {
		return "decode at " + d;
	}
	if (owner.binding->renderEffects() != owner.effects()) {
		return "render copy";
	}
	if (owner.binding->renderModFXParam() != owner.view->modFXParam()) {
		return "render copy's mod FX knob";
	}
	return {};
}

} // namespace

std::string chainIncoherence(::Song& song) {
	for (const Output* output : std::initializer_list<const Output*>{song.live.media.first_output,
	                                                                 song.live.media.first_hibernating_instrument}) {
		for (; output != nullptr; output = output->next) {
			if ((output->type != OutputType::KIT && output->type != OutputType::AUDIO) || !output->id()) {
				continue;
			}
			const deluge::project::DocOutput* record = song.project.output_structure.find(*output->id());
			if (record == nullptr) {
				continue;
			}
			const std::string where = "output " + std::to_string(*output->id()) + " effects: ";
			if (!record->effects) {
				return where + "no chain";
			}
			const std::optional<deluge::model::EffectsOwner> owner = deluge::bridge::chainAt(
			    {.kind = deluge::project::ChainAddress::Kind::OUTPUT, .id = *output->id()}, song);
			if (!owner) {
				return where + "no owner";
			}
			if (const std::string d = chainDifference(*owner, *record->effects, song.getInputTickMagnitude());
			    !d.empty()) {
				return where + d;
			}
		}
	}
	if (const std::string d = chainDifference(*song.live.master_channel.effectsOwner(),
	                                          *song.project.master_effects.get(), song.getInputTickMagnitude());
	    !d.empty()) {
		return "master effects: " + d;
	}
	return {};
}

namespace {

/// The first param of an engine @p mode does not play that @p manager holds: a value other than its default,
/// automation, or a cable rooted at it.
std::string parkedIn(ParamManager& manager, deluge::instruments::classic::SynthMode mode) {
	namespace classic = deluge::instruments::classic;
	// A sound's manager holds its patched set at summaries[1] and its cables at summaries[2]
	if (!manager.containsAnyMainParamCollections()) {
		return {};
	}
	if (auto* patched = static_cast<PatchedParamSet*>(manager.summaries[1].paramCollection)) {
		for (const deluge::plugin::ParamInfo& row : classic::kParams) {
			const std::optional<classic::RuntimeSlot> slot = classic::runtime_slot(row.id);
			if (!slot || slot->set != classic::RuntimeSet::Patched || classic::param_is_live(mode, row.id)) {
				continue;
			}
			const deluge::project::DocAutoParam* lane = patched->findDocParamForKey(slot->index);
			if (lane != nullptr
			    && (base_value(patched->baselineOf(slot->index), *lane) != row.default_value
			        || !lane->nodes().empty())) {
				return std::string{"parked value "} + std::string{row.file_name};
			}
		}
	}
	if (PatchCableSet* cables = manager.getPatchCableSetAllowJibberish()) {
		for (int32_t c = 0; c < cables->numPatchCables; c++) {
			const deluge::plugin::ParamId root =
			    classic::flat_param_id(cables->patchCables[c].destination.param_index());
			if (!classic::param_is_live(mode, root)) {
				return "parked cable to " + std::to_string(root.value);
			}
		}
	}
	return {};
}

/// The first parked param @p sound's knobs name: a mod knob's target or a learned MIDI knob's.
std::string parkedKnob(::Sound& sound, ::Song& song) {
	namespace classic = deluge::instruments::classic;
	const classic::SynthMode mode = sound.getSynthMode();
	for (const auto& button : sound.modKnobs) {
		for (const ModKnob& knob : button) {
			if (knob.target && knob.target->space == deluge::project::ParamSpace::ENGINE
			    && !classic::target_is_live(mode, knob.target->id)) {
				return "parked mod knob on " + std::to_string(knob.target->id.value);
			}
		}
	}
	if (const auto saved =
	        deluge::bridge::savedKnobsOf(song, *sound.effectsOwner(), deluge::bridge::controlsAddressOf(sound))) {
		for (const deluge::project::Mapping& knob : *saved) {
			const deluge::project::ParamTarget& param = std::get<deluge::project::OwnerParamTarget>(knob.target).param;
			if (param.space == deluge::project::ParamSpace::ENGINE && !classic::target_is_live(mode, param.id)) {
				return "parked MIDI knob on " + std::to_string(param.id.value);
			}
		}
	}
	return {};
}

} // namespace

std::string parkedIncoherence(::Song& song) {
	for (const ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			Clip* clip = (*clips)[c];
			if (clip->type != ClipType::INSTRUMENT) {
				continue;
			}
			auto* instrumentClip = static_cast<InstrumentClip*>(clip);
			if (clip->output->type == OutputType::SYNTH) {
				auto* sound = static_cast<SoundInstrument*>(clip->output);
				if (std::string what = parkedIn(clip->paramManager, sound->getSynthMode()); !what.empty()) {
					return "synth clip: " + what;
				}
			}
			for (NoteRow& row : instrumentClip->noteRows) {
				if (row.drum != nullptr && row.drum->type == DrumType::SOUND) {
					auto* drum = static_cast<SoundDrum*>(row.drum);
					if (std::string what = parkedIn(row.paramManager, drum->getSynthMode()); !what.empty()) {
						return "kit row: " + what;
					}
				}
			}
		}
	}
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		std::string what;
		forEachSound(*output, [&](Sound& sound, const std::string& owner) {
			if (what.empty()) {
				if (std::string knob = parkedKnob(sound, song); !knob.empty()) {
					what = owner + ": " + knob;
				}
			}
		});
		if (!what.empty()) {
			return what;
		}
	}
	return {};
}

namespace {

std::string mismatch(const char* what, size_t at) {
	return std::string(what) + " differ at " + std::to_string(at);
}

std::string clip_list_incoherence(const ClipArray& clips, std::span<const deluge::project::ClipId> order,
                                  const deluge::project::Topology& topology, const char* name) {
	if (clips.size() != order.size()) {
		return std::string(name) + ": " + std::to_string(order.size()) + " clips recorded, "
		       + std::to_string(clips.size()) + " in the song";
	}
	for (size_t i = 0; i < clips.size(); ++i) {
		const Clip* clip = clips[i];
		if (order[i] != deluge::project::ClipId{clip->id()}) {
			return mismatch(name, i);
		}
		const std::optional<uint32_t> output = clip->output != nullptr ? clip->output->id() : std::nullopt;
		if (topology.track_of(order[i]) != std::optional{deluge::project::TrackId{output.value_or(0)}}) {
			return std::string(name) + ": clip " + std::to_string(clip->id()) + "'s track differs";
		}
	}
	return {};
}

/// @return Why the published track table's track for @p output is not @p track's instances, or empty.
std::string instance_incoherence(const Output& output, const deluge::project::Track& track) {
	const deluge::model::TrackTable* table = deluge::model::tracks_table_of(*currentSong);
	const deluge::model::TrackEntry* published = table != nullptr ? table->find(output) : nullptr;
	if (published == nullptr) {
		return {}; // no table yet, or an output it does not hold yet: the render reads its records
	}
	if (published->views.size() != track.instances.size()) {
		return "track " + std::to_string(std::to_underlying(track.id)) + ": instance count differs";
	}
	for (size_t i = 0; i < track.instances.size(); i++) {
		const deluge::model::InstanceView& view = published->views[i];
		const deluge::project::Instance& recorded = track.instances[i];
		const uint32_t clip = view.clip != nullptr ? view.clip->id() : 0;
		if (view.id != recorded.id || view.pos != recorded.pos || view.length != recorded.length
		    || deluge::project::ClipId{clip} != recorded.clip) {
			return "track " + std::to_string(std::to_underlying(track.id)) + ": " + mismatch("instances", i) + " pos "
			       + std::to_string(view.pos) + "/" + std::to_string(recorded.pos) + " length "
			       + std::to_string(view.length) + "/" + std::to_string(recorded.length) + " clip "
			       + std::to_string(clip) + "/" + std::to_string(std::to_underlying(recorded.clip));
		}
	}
	return {};
}

std::string kit_incoherence(const Kit& kit, const deluge::project::Track& track) {
	if (!track.device.kit) {
		return "track " + std::to_string(std::to_underlying(track.id)) + ": a kit with no rows recorded";
	}
	const auto& rows = track.device.kit->rows;
	size_t i = 0;
	for (const Drum* drum = kit.drum_at(i); drum != nullptr; drum = kit.drum_at(++i)) {
		if (i >= rows.size() || !drum->id() || rows[i].id != deluge::project::KitRowId{*drum->id()}) {
			return "track " + std::to_string(std::to_underlying(track.id)) + ": kit " + mismatch("rows", i);
		}
	}
	if (i != rows.size()) {
		return "track " + std::to_string(std::to_underlying(track.id)) + ": kit rows differ in count";
	}
	return {};
}

} // namespace

/// @return Why a clip's rows are not as the records have them: every row bound with an id, no id held twice in the
///         song, and a kit clip row's link the id of the drum it plays (none for none); or empty.
std::string note_row_incoherence(::Song& song) {
	std::set<deluge::project::NoteRowId> row_ids;
	for (const ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (Clip* clip : *list) {
			if (clip->type != ClipType::INSTRUMENT) {
				continue;
			}
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			const bool kit = clip->output != nullptr && clip->output->type == OutputType::KIT;
			for (NoteRow& row : instrument_clip->noteRows) {
				const std::optional<deluge::project::NoteRowId> id = row.row_id();
				if (!id) {
					return "clip " + std::to_string(clip->id()) + ": a row has no id";
				}
				if (!row_ids.insert(*id).second) {
					return "note rows: id " + std::to_string(std::to_underlying(*id)) + " is held twice";
				}
				if (!kit) {
					continue;
				}
				const std::optional<uint32_t> drum = row.drum != nullptr ? row.drum->id() : std::nullopt;
				const std::optional<deluge::project::KitRowId> link = row.doc_kit_row();
				if (link != (drum ? std::optional{deluge::project::KitRowId{*drum}} : std::nullopt)) {
					return "clip " + std::to_string(clip->id()) + ": row " + std::to_string(std::to_underlying(*id))
					       + "'s link is not its drum's id";
				}
			}
		}
	}
	return {};
}

std::string topology_incoherence(::Song& song) {
	const deluge::project::Topology& topology = song.project.topology;
	size_t i = 0;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next, ++i) {
		if (i >= topology.track_count()) {
			return "tracks: the song has more outputs than recorded tracks";
		}
		const deluge::project::Track& track = topology.tracks()[i];
		if (!output->id() || track.id != deluge::project::TrackId{*output->id()}) {
			return mismatch("tracks", i);
		}
		if ((output->type == OutputType::KIT) != (track.device.kind == deluge::project::DeviceKind::KIT)) {
			return "track " + std::to_string(std::to_underlying(track.id)) + ": device kind differs";
		}
		if (output->type == OutputType::KIT) {
			if (std::string what = kit_incoherence(static_cast<const Kit&>(*output), track); !what.empty()) {
				return what;
			}
		}
		if (std::string what = instance_incoherence(*output, track); !what.empty()) {
			return what;
		}
	}
	if (i != topology.track_count()) {
		return "tracks: more recorded tracks than the song has outputs";
	}
	std::set<deluge::project::InstanceId> instance_ids;
	for (const deluge::project::Track& track : topology.tracks()) {
		for (const deluge::project::Instance& instance : track.instances) {
			if (!instance_ids.insert(instance.id).second) {
				return "instances: id " + std::to_string(std::to_underlying(instance.id)) + " is held twice";
			}
		}
	}
	if (std::string what =
	        clip_list_incoherence(song.live.clips.session_clips, topology.session_clips, topology, "session clips");
	    !what.empty()) {
		return what;
	}
	if (std::string what = clip_list_incoherence(song.live.clips.arrangement_only_clips,
	                                             topology.arrangement_only_clips, topology, "arrangement-only clips");
	    !what.empty()) {
		return what;
	}
	return note_row_incoherence(song);
}

int32_t expectSongCoherent(::Song& song, const char* leg, CoherenceChecks checks) {
	const char* label = checks.expect_incoherent ? "EXPECTED-INCOHERENT" : "FAIL";
	int32_t failures = 0;
	auto check = [&](Sound& sound, const std::string& owner) {
		if (const std::string what = soundIncoherence(sound, song, checks); !what.empty()) {
			std::printf("SLOT-COHERENT %s leg=%s %s: %s\n", label, leg, owner.c_str(), what.c_str());
			failures++;
		}
	};
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		forEachSound(*output, check);
	}
	for (Output* sleeping = song.live.media.first_hibernating_instrument; sleeping != nullptr;
	     sleeping = sleeping->next) {
		forEachSound(*sleeping, check);
	}
	if (checks.controls) {
		failures += ownControlsIncoherent(song, leg, label);
	}
	if (checks.chains) {
		if (const std::string what = chainIncoherence(song); !what.empty()) {
			std::printf("SLOT-COHERENT %s leg=%s %s\n", label, leg, what.c_str());
			failures++;
		}
	}
	if (checks.parked) {
		if (const std::string what = parkedIncoherence(song); !what.empty()) {
			std::printf("SLOT-COHERENT %s leg=%s %s\n", label, leg, what.c_str());
			failures++;
		}
	}
	if (checks.topology) {
		if (const std::string what = topology_incoherence(song); !what.empty()) {
			std::printf("SLOT-COHERENT %s leg=%s topology: %s\n", label, leg, what.c_str());
			failures++;
		}
	}
	if (checks.song_settings) {
		if (const std::string what = songSettingsIncoherence(song); !what.empty()) {
			std::printf("SLOT-COHERENT %s leg=%s song-settings: %s\n", label, leg, what.c_str());
			failures++;
		}
	}
	return failures;
}

std::string instance_writes_failure(const char* prefix) {
	const uint32_t writes = deluge::channel::render_instance_writes();
	std::printf("%s-INSTANCE-WRITES render=%u overflows=%u\n", prefix, static_cast<unsigned>(writes),
	            static_cast<unsigned>(deluge::channel::take_instance_overflows()));
	if (writes != 0) {
		return "the render wrote arrangement instances itself, not through the take's working copy";
	}
	if (deluge::channel::take_instance_overflows() != 0) {
		return "a take's instance found no room in its working copy";
	}
	return {};
}

std::string render_walk_failure(const char* prefix) {
	const model::RenderWalkCounts counts = model::render_walk_counts();
	std::printf("%s-TOPOLOGY-WALK snapshot=%u missing=%u changed_mid_walk=%u\n", prefix,
	            static_cast<unsigned>(counts.snapshot), static_cast<unsigned>(counts.missing),
	            static_cast<unsigned>(counts.changed_mid_walk));
	const model::InstanceReadCounts reads = model::instance_read_counts();
	std::printf("%s-TOPOLOGY-INSTANCES snapshot=%u render=%u lists=%u mismatches=%u missing=%u\n", prefix,
	            static_cast<unsigned>(reads.snapshot), static_cast<unsigned>(reads.render_snapshot),
	            static_cast<unsigned>(reads.lists), static_cast<unsigned>(reads.mismatches),
	            static_cast<unsigned>(reads.missing));
	if (counts.changed_mid_walk != 0) {
		return "a walk over the snapshot changed the lists it stands for";
	}
	const model::TrackShadowCounts table = model::track_shadow_counts();
	std::printf("%s-TRACK-TABLE agreed=%u mismatches=%u publishes=%u\n", prefix, static_cast<unsigned>(table.agreed),
	            static_cast<unsigned>(table.mismatches), static_cast<unsigned>(table.publishes));
	if (reads.mismatches != 0) {
		return "the render read arrangement instances from the table that its outputs' lists do not hold";
	}
	if (table.mismatches != 0) {
		return "the published track table differed from the instances at a block start: a write did not publish";
	}
	if (counts.missing != 0) {
		return "a walk found no published snapshot of its song and visited nothing";
	}
	if (reads.missing != 0) {
		return "the render read the instances of an output the published table does not hold";
	}
	const uint32_t rows_missing = model::kit_rows_missing();
	std::printf("%s-KIT-ROWS missing=%u\n", prefix, static_cast<unsigned>(rows_missing));
	if (rows_missing != 0) {
		return "the render read the rows of a kit the published table does not hold";
	}
	return {};
}

std::string topology_shadow_failure(const char* prefix) {
	const model::TopologyShadowCounts counts = model::topology_shadow_counts();
	std::printf("%s-TOPOLOGY-SHADOW agreed=%u mismatches=%u missing=%u sites=%s\n", prefix,
	            static_cast<unsigned>(counts.agreed), static_cast<unsigned>(counts.mismatches),
	            static_cast<unsigned>(counts.missing), model::topology_mismatch_sites().c_str());
	if (counts.mismatches != 0) {
		return "the published snapshot differed from the render's lists";
	}
	if (counts.agreed == 0) {
		return "no block found a published snapshot that matched, so nothing was compared";
	}
	return {};
}

} // namespace deluge::harness
