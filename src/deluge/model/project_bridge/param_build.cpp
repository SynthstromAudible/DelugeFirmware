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

#include "model/project_bridge/param_build.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_store_handle.h"

#include "base/error.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/fx/chain_params.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/song.h"
#include "project/topology/ids.h"
import std.compat;
import deluge.instruments.classic.patch;
import deluge.note_devices.arp.params;

namespace deluge::bridge {

namespace params = deluge::modulation::params;

namespace {

/// The collections an owner kind's manager holds.
enum class Shape : uint8_t { SOUND, KIT, MIDI, CV, AUDIO, DRUM_ARP };

Shape shape_of(const ParamOwner& owner) {
	if (const auto* drum = std::get_if<Drum*>(&owner)) {
		return (*drum)->type == DrumType::SOUND ? Shape::SOUND : Shape::DRUM_ARP;
	}
	switch (std::get<Output*>(owner)->type) {
	case OutputType::SYNTH:
		return Shape::SOUND;
	case OutputType::KIT:
		return Shape::KIT;
	case OutputType::MIDI_OUT:
		return Shape::MIDI;
	case OutputType::CV:
		return Shape::CV;
	default:
		return Shape::AUDIO;
	}
}

/// Set @p into up for @p shape, at the kind's defaults.
Error setup(Shape shape, ParamManagerForTimeline& into) {
	switch (shape) {
	case Shape::SOUND:
		if (const Error error = into.setupWithPatching(); error != Error::NONE) {
			return error;
		}
		Sound::initParams(&into);
		return Error::NONE;
	case Shape::KIT:
		if (const Error error = into.setupUnpatched(note_devices::arp::params::Owner::Kit); error != Error::NONE) {
			return error;
		}
		model::initGlobalParams(&into);
		return Error::NONE;
	case Shape::MIDI:
		return into.setupMIDI();
	case Shape::CV:
		return into.setupArpOnly(note_devices::arp::params::Owner::Clip);
	case Shape::DRUM_ARP:
		return into.setupArpOnly(note_devices::arp::params::Owner::Row);
	case Shape::AUDIO:
		if (const Error error = into.setupUnpatched(); error != Error::NONE) {
			return error;
		}
		model::initGlobalParams(&into);
		return Error::NONE;
	}
	return Error::NONE;
}

/// Make @p cables the cables @p slot names, its depths and records the slot's. False when out of memory.
bool build_cables(project::DocParamManager& slot, const ParamStoreHandle& store, PatchCableSet& cables) {
	for (const project::DocCable& cable : slot.cables) {
		instruments::classic::patch::CableTarget target;
		PatchSource source;
		PatchCableSet::dissectParamId(cable.depth.value, &target, &source);
		if (cables.appendCable(
		        {source, target, static_cast<instruments::classic::patch::CablePolarity>(cable.polarity)})
		    == nullptr) {
			return false;
		}
	}
	cables.bindDepthsExternal(store);
	cables.bindCables(store);
	return true;
}

/// Make @p midi's CCs the ones @p slot names, reading their lanes there. False when out of memory.
bool build_ccs(project::DocParamManager& slot, const ParamStoreHandle& store, MIDIParamCollection& midi) {
	for (const project::DocMidiParam& cc : slot.midi_params) {
		if (midi.params.getOrCreateParamFromCC(cc.cc, project::base_value(midi.baselineOf(cc.cc), cc.param))
		    == nullptr) {
			return false;
		}
	}
	midi.bindTreeMidi(store);
	return true;
}

/// The baselines a manager built for an owner reads (@p owner's in @p model, or none), and where its lanes are.
struct Frame {
	const project::Song* model;
	project::OwnerId owner;
	ParamStoreHandle store;
};

/// Bind @p set to its store in @p slot as it stands there, or, when the slot holds none, make the set's defaults the
/// slot's store, each an offset from @p frame's baselines.
void bind_set(project::DocParamManager& slot, ParamSet& set, ParamCollectionSummary& summary, Frame frame) {
	std::optional<project::DocParamSet>* store = storeFor(slot, set.getParamKind());
	if (store == nullptr) {
		return;
	}
	if (store->has_value()) {
		set.setBaselineOwner(frame.model, frame.owner);
		set.bindTreeStore(frame.store);
		set.projectFromStoreAfterRead(&summary);
		return;
	}
	set.bindDomStore();
	*store = *set.domStore();
	set.bindTreeStore(frame.store);
	set.rebaseTo(frame.model, frame.owner);
}

} // namespace

bool build_from_model(project::Song& project, const ParamOwner& owner, const ParamOwnerKey& key,
                      ParamManagerForTimeline& into) {
	if (setup(shape_of(owner), into) != Error::NONE) {
		into.destructAndForgetMainParamCollections();
		return false;
	}
	project::DocParamManager& slot = tree_slot(project, key);
	const std::optional<project::OwnerId> owner_of_lanes = baseline_owner_of(project, key);
	const Frame frame{.model = owner_of_lanes ? &project : nullptr,
	                  .owner = owner_of_lanes.value_or(project::OwnerId{}),
	                  .store = ParamStoreHandle{.model = &project, .owner = key}};
	for (ParamCollectionSummary& summary : into.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		bool built = true;
		switch (collection->getParamKind()) {
		case params::Kind::Expression: // a clip's or a row's own: it stays with the clip, and is never built here
			break;
		case params::Kind::PatchCable:
			collection->setBaselineOwner(frame.model, frame.owner);
			built = build_cables(slot, frame.store, *static_cast<PatchCableSet*>(collection));
			break;
		case params::Kind::Midi:
			collection->setBaselineOwner(frame.model, frame.owner);
			built = build_ccs(slot, frame.store, *static_cast<MIDIParamCollection*>(collection));
			break;
		default:
			bind_set(slot, *static_cast<ParamSet*>(collection), summary, frame);
			break;
		}
		if (!built) {
			into.destructAndForgetMainParamCollections();
			return false;
		}
	}
	// A sound's cables play once their routing is compiled, as a manager carried over kept it compiled
	if (shape_of(owner) == Shape::SOUND) {
		Sound* sound = std::holds_alternative<Drum*>(owner)
		                   ? static_cast<Sound*>(static_cast<SoundDrum*>(std::get<Drum*>(owner)))
		                   : static_cast<Sound*>(static_cast<SoundInstrument*>(std::get<Output*>(owner)));
		into.getPatchCableSet()->setupPatching(*sound, into);
	}
	return true;
}

namespace {

/// @return Whether the lanes at (@p owner, @p clipId) are parked: no listed clip with that id plays them on that owner.
bool parked(::Song& song, const ParamOwner& owner, uint32_t clipId) {
	Clip* clip = song.clipForId(clipId);
	if (clip == nullptr) {
		return true; // unlisted, waiting for its undo
	}
	// By id, as the lanes are keyed: an owner holding another's id must not take that one's live lanes as parked
	if (const auto* output = std::get_if<Output*>(&owner)) {
		return clip->output == nullptr || clip->output->id() != (*output)->id()
		       || !clip->paramManager.containsAnyMainParamCollections();
	}
	if (clip->type != ClipType::INSTRUMENT) {
		return true;
	}
	const std::optional<uint32_t> drumId = std::get<Drum*>(owner)->id();
	for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
		if (row.drum != nullptr && row.drum->id() == drumId && row.params().containsAnyMainParamCollections()) {
			return false;
		}
	}
	return true;
}

/// The owner's id in the model, or nullopt (an owner the song has not adopted).
std::optional<project::OwnerId> owner_id(const ParamOwner& owner) {
	if (const auto* drum = std::get_if<Drum*>(&owner)) {
		return (*drum)->id() ? std::optional{project::OwnerId::drum(*(*drum)->id())} : std::nullopt;
	}
	const Output* output = std::get<Output*>(owner);
	return output->id() ? std::optional{project::OwnerId::instrument(*output->id())} : std::nullopt;
}

/// The owner's clipless slot: an output's, a sound drum's; nullptr for another drum.
ParamManagerForTimeline* clipless_slot_of(const ParamOwner& owner) {
	if (const auto* drum = std::get_if<Drum*>(&owner)) {
		return (*drum)->type == DrumType::SOUND ? &static_cast<SoundDrum*>(*drum)->clipless_slot() : nullptr;
	}
	return &std::get<Output*>(owner)->clipless_slot();
}

/// The owner's "its clipless slot holds a view" flag; nullptr for a drum with no slot.
bool* clipless_view_flag_of(const ParamOwner& owner) {
	if (const auto* drum = std::get_if<Drum*>(&owner)) {
		return (*drum)->type == DrumType::SOUND ? &static_cast<SoundDrum*>(*drum)->clipless_is_view_ : nullptr;
	}
	return &std::get<Output*>(owner)->clipless_is_view_;
}

/// Whether a listed clip plays params of @p owner's.
bool any_clip_on(::Song& song, const ParamOwner& owner) {
	for (Clip* clip : AllClips::everywhere(&song)) {
		if (clip->type == ClipType::INSTRUMENT && std::holds_alternative<Drum*>(owner)) {
			for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
				if (row.drum == std::get<Drum*>(owner) && row.params().containsAnyMainParamCollections()) {
					return true;
				}
			}
		}
		else if (const auto* output = std::get_if<Output*>(&owner);
		         output != nullptr && clip->output == *output && clip->paramManager.containsAnyMainParamCollections()) {
			return true;
		}
	}
	return false;
}

/// Rebuild @p owner's clipless set from its (owner, none) lanes, or leave it empty when the model holds none.
void rebuild_clipless(project::Song& project, const ParamOwner& owner, const project::OwnerId& id) {
	ParamManagerForTimeline* slot = clipless_slot_of(owner);
	if (slot == nullptr) {
		return;
	}
	// Built aside, then swapped in under the render's exclusion: the render never reads a half-made or freed set
	ParamManagerForTimeline built;
	const ParamOwnerKey key{project::BackedParamKey{id, std::nullopt}};
	const bool made = read_tree_slot(project, key) != nullptr && build_from_model(project, owner, key, built);
	AudioExcludedSection section;
	*clipless_view_flag_of(owner) = false;
	slot->destructAndForgetParamCollections();
	if (made) {
		slot->receive(built);
	}
}

/// End @p owner's clipless set before its (owner, none) lanes go: nothing is left bound to them.
void end_clipless(const ParamOwner& owner) {
	if (ParamManagerForTimeline* slot = clipless_slot_of(owner)) {
		AudioExcludedSection section;
		*clipless_view_flag_of(owner) = false;
		slot->destructAndForgetParamCollections();
	}
}

} // namespace

void park_params(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& manager, bool view) {
	if (!manager.containsAnyMainParamCollections()) {
		return;
	}
	// The expression set stays with the clip: it resolves from a store of its own from here, so no slot the model
	// re-keys or drops dangles under it
	if (ExpressionParamSet* expression = manager.getExpressionParamSet()) {
		expression->ownExternalStore();
	}
	const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip);
	if (!key) {
		// Not adopted yet: the owner holds the set itself, by the clip's id
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			deluge::bridge::hold_params(*drum, &clip, &manager, false);
		}
		else {
			deluge::bridge::hold_params(std::get<Output*>(owner), &clip, &manager, false);
		}
		return;
	}
	if (!bound_to_tree(manager)) {
		bind_to_tree(song.project, *key, manager); // its lanes, where the next attach finds them
	}
	manager.destructAndForgetMainParamCollections(); // the expression set stays with the clip
	if (view && !std::holds_alternative<project::ClipId>(*key)) {
		show_parked_lanes(song, owner);
	}
}

bool park_lanes(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& manager) {
	if (!manager.containsAnyMainParamCollections()) {
		return true;
	}
	const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip);
	if (!key) {
		return false; // not adopted yet: only a hand-over of the collections parks them
	}
	if (ExpressionParamSet* expression = manager.getExpressionParamSet()) {
		expression->ownExternalStore();
	}
	if (!bound_to_tree(manager)) {
		bind_to_tree(song.project, *key, manager);
	}
	return true; // the owner's view waits until the collections have left their row (show_parked_lanes)
}

void show_parked_lanes(::Song& song, const ParamOwner& owner) {
	// An owner with no clip and no clipless set plays its first parked lanes, as main played its first backup
	ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	const std::optional<project::OwnerId> id = owner_id(owner);
	if (clipless == nullptr || clipless->containsAnyMainParamCollections() || !id || any_clip_on(song, owner)) {
		return;
	}
	for (const project::BackedParamKey& entry : song.project.backed_params.keys_of(*id)) {
		if (entry.clip_id && parked(song, owner, *entry.clip_id)) {
			if (build_from_model(song.project, owner, ParamOwnerKey{entry}, *clipless)) {
				*clipless_view_flag_of(owner) = true;
			}
			return;
		}
	}
}

namespace {
bool take_parked_lanes(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& into);
} // namespace

bool take_parked(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& into) {
	if (!take_parked_lanes(song, owner, clip, into)) {
		return false;
	}
	// The clip's own expression set, on a store of its own while parked, reads its lanes from the clip's key again
	if (const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip)) {
		bind_to_tree(song.project, *key, into);
	}
	return true;
}

bool can_take_parked(::Song& song, const ParamOwner& owner, const Clip& clip) {
	const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip);
	const std::optional<project::OwnerId> id = owner_id(owner);
	const auto held = [&](bool exact) {
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			return (exact ? deluge::bridge::held_params_exact(*drum, &clip) : deluge::bridge::held_params(*drum, &clip))
			       != nullptr;
		}
		const auto output = std::get<Output*>(owner);
		return (exact ? deluge::bridge::held_params_exact(output, &clip) : deluge::bridge::held_params(output, &clip))
		       != nullptr;
	};
	// As take_parked_lanes looks, in its order, taking nothing
	const bool adopted = std::holds_alternative<Drum*>(owner)
	                         ? std::get<Drum*>(owner)->doc() != nullptr && id.has_value()
	                         : std::get<Output*>(owner)->doc() != nullptr && id.has_value();
	if (!key || !adopted) {
		if (held(false)) {
			return true;
		}
		if (!key) {
			return false;
		}
	}
	if (held(true) || (read_tree_slot(song.project, *key) != nullptr && parked(song, owner, clip.id()))) {
		return true;
	}
	ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	if (clipless != nullptr && !*clipless_view_flag_of(owner) && clipless->containsAnyMainParamCollections()) {
		return true;
	}
	if (held(false)) {
		return true;
	}
	if (!id || std::holds_alternative<project::ClipId>(*key)) {
		return false;
	}
	return std::ranges::any_of(song.project.backed_params.keys_of(*id), [&](const project::BackedParamKey& entry) {
		return entry.clip_id && *entry.clip_id != clip.id() && parked(song, owner, *entry.clip_id);
	});
}

namespace {
bool take_parked_lanes(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& into) {
	// A view of parked lanes is no clipless set: a clip attaching to the owner ends it
	if (ParamManagerForTimeline* view = clipless_slot_of(owner); view != nullptr && *clipless_view_flag_of(owner)) {
		view->destructAndForgetParamCollections();
		*clipless_view_flag_of(owner) = false;
	}
	const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip);
	const std::optional<project::OwnerId> id = owner_id(owner);
	const bool adopted = std::holds_alternative<Drum*>(owner)
	                         ? std::get<Drum*>(owner)->doc() != nullptr && id.has_value()
	                         : std::get<Output*>(owner)->doc() != nullptr && id.has_value();
	if (!key || !adopted) {
		// Not adopted yet: the sets the owner holds first (for the clip, then its clipless set), as main took it, so an
		// owner handed another's id before adoption takes its own params, not that one's parked lanes
		ParamManager* taken = nullptr;
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			taken = deluge::bridge::held_params(*drum, &clip, &into);
		}
		else {
			taken = deluge::bridge::held_params(std::get<Output*>(owner), &clip, &into);
		}
		if (taken != nullptr) {
			if (key) {
				bind_to_tree(song.project, *key, into);
			}
			return true;
		}
		if (!key) {
			return false;
		}
	}
	// A set the owner holds for this clip (a load read it before the owner had its id)
	const auto from_backup = [&](bool exact) {
		ParamManager* taken = nullptr;
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			taken = exact ? deluge::bridge::held_params_exact(*drum, &clip, &into)
			              : deluge::bridge::held_params(*drum, &clip, &into);
		}
		else {
			taken = exact ? deluge::bridge::held_params_exact(std::get<Output*>(owner), &clip, &into)
			              : deluge::bridge::held_params(std::get<Output*>(owner), &clip, &into);
		}
		if (taken != nullptr) {
			bind_to_tree(song.project, *key, into);
		}
		return taken != nullptr;
	};
	if (from_backup(true)) {
		return true;
	}
	// Its own parked lanes
	if (read_tree_slot(song.project, *key) != nullptr && parked(song, owner, clip.id())) {
		return build_from_model(song.project, owner, *key, into);
	}
	// The owner's clipless set, moved in (an audio clip's lanes are its own: it takes no other's). A view of parked
	// lanes is no clipless set: it goes, and the parked lanes are taken below.
	ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	if (clipless != nullptr && clipless->containsAnyMainParamCollections()) {
		into.receive(*clipless); // the clip keeps its own expression set if it has one, as main's steal did
		bind_to_tree(song.project, *key, into);
		if (id) {
			song.project.backed_params.remove(*id, std::nullopt,
			                                  deluge::edits::sink<deluge::project::BackedParamRecords>(
			                                      song.project)); // taken, as main's backup let it go
		}
		return true;
	}
	if (from_backup(false)) { // the first set a load parked for another of its clips
		return true;
	}
	if (!id || std::holds_alternative<project::ClipId>(*key)) {
		return false;
	}
	// The first parked lanes of another of the owner's clips, moved to this clip's key
	for (const project::BackedParamKey& entry : song.project.backed_params.keys_of(*id)) {
		if (!entry.clip_id || *entry.clip_id == clip.id() || !parked(song, owner, *entry.clip_id)) {
			continue;
		}
		const ParamOwnerKey from{entry};
		const std::optional<uint32_t> source = entry.clip_id;
		copy_lanes(song.project, from, *key);
		if (!build_from_model(song.project, owner, *key, into)) {
			return false; // the other clip keeps its lanes
		}
		song.project.backed_params.remove(*id, source,
		                                  deluge::edits::sink<deluge::project::BackedParamRecords>(
		                                      song.project)); // taken, as main's backup let it go
		return true;
	}
	return false;
}
} // namespace

void clip_destroyed(::Song& song, Clip& clip) {
	const uint32_t clipId = clip.id();
	project::Song& project = song.project;
	// An audio clip's lanes are its track's clipless lanes from now on
	if (clip.type == ClipType::AUDIO && clip.output != nullptr && clip.output->id()) {
		if (const project::DocParamManager* lanes = project.clip_params.find(clipId)) {
			const project::OwnerId owner = project::OwnerId::instrument(*clip.output->id());
			project::DocParamManager copy = *lanes;
			copy.expression.reset();
			{
				const project::EditGuard guard{project::ModelEdit::ParamStore};
				project.backed_params.write(owner, std::nullopt,
				                            deluge::edits::sink<deluge::project::BackedParamRecords>(project)) =
				    std::move(copy);
			}
			rebuild_clipless(project, clip.output, owner);
		}
	}
	// Each owner's lanes for the clip become its clipless lanes, replacing any
	std::vector<project::OwnerId> owners;
	for (const auto& [key, lanes] : project.backed_params.by_owner) {
		if (key.clip_id == clipId) {
			owners.push_back(key.owner);
		}
	}
	for (const project::OwnerId& owner_key : owners) {
		std::optional<ParamOwner> owner;
		if (owner_key.kind == project::OwnerId::Kind::INSTRUMENT) {
			if (Output* output = outputWithId(song, owner_key.id)) {
				owner = output;
			}
		}
		else if (Drum* drum = drumWithId(song, owner_key.id)) {
			owner = drum;
		}
		if (owner) {
			end_clipless(*owner); // nothing bound to the (owner, none) lanes as they go
		}
		// The clip's lanes move under the owner's clipless key, so a manager bound to the clip's key finds none
		const project::DocParamManager* const lanes = project.backed_params.find(owner_key, clipId);
		if (lanes == nullptr) {
			continue; // gone with the owner's clipless lanes: nothing of the clip's left to move
		}
		project::DocParamManager moved = *lanes;
		moved.expression.reset(); // a clip's expression set owns its store once parked
		project.backed_params.remove(owner_key, clipId,
		                             deluge::edits::sink<deluge::project::BackedParamRecords>(project));
		project.backed_params.put(project::BackedParamKey{.owner = owner_key, .clip_id = std::nullopt},
		                          std::move(moved), deluge::edits::sink<deluge::project::BackedParamRecords>(project));
		if (owner) {
			rebuild_clipless(project, *owner, owner_key);
		}
	}
	deluge::bridge::held_clip_gone(song, clipId); // an owner not adopted yet: its pending backups
}

void for_each_parked(::Song& song, const ParamOwner& owner,
                     deluge::base::function_ref<void(ParamManagerForTimeline&)> visit) {
	const std::optional<project::OwnerId> id = owner_id(owner);
	if (!id) {
		return;
	}
	std::vector<ParamOwnerKey> keys;
	for (const project::BackedParamKey& entry : song.project.backed_params.keys_of(*id)) {
		if (entry.clip_id && parked(song, owner, *entry.clip_id)) {
			keys.emplace_back(entry);
		}
	}
	for (const ParamOwnerKey& key : keys) {
		ParamManagerForTimeline lanes;
		if (build_from_model(song.project, owner, key, lanes)) {
			visit(lanes);
		}
	}
}

void bind_clipless(::Song& song, const ParamOwner& owner) {
	ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	if (clipless == nullptr || !clipless->containsAnyMainParamCollections() || *clipless_view_flag_of(owner)) {
		return; // a view is bound to the parked lanes it shows
	}
	if (const std::optional<ParamOwnerKey> key = tree_key_for(owner, nullptr)) {
		bind_to_tree(song.project, *key, *clipless);
	}
}

void bind_all_clipless(::Song& song) {
	const auto bind_output = [&](Output& output) {
		bind_clipless(song, &output);
		if (output.type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND) {
					bind_clipless(song, drum);
				}
			}
		}
	};
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		bind_output(*output);
	}
	for (Output* output : song.live.parked.parked()) {
		bind_output(*output);
	}
}

void drop_clip_keyed_params(::Song& song) {
	std::vector<ParamHolder> holders;
	for_each_held(song, [&](ParamHolder owner, uint32_t, ParamManager&) { holders.push_back(owner); });
	for (ParamHolder owner : holders) {
		held_of(owner)->clear();
	}
	// Each owner's parked lanes and its view of them
	std::vector<ParamOwner> owners;
	const auto add_output = [&](Output& output) {
		owners.emplace_back(&output);
		if (output.type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND) {
					owners.emplace_back(drum);
				}
			}
		}
	};
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		add_output(*output);
	}
	for (Output* output : song.live.parked.parked()) {
		add_output(*output);
	}
	for (const ParamOwner& owner : owners) {
		if (bool* view = clipless_view_flag_of(owner); view != nullptr && *view) {
			end_clipless(owner);
		}
		const std::optional<project::OwnerId> id = owner_id(owner);
		if (!id) {
			continue;
		}
		std::vector<std::optional<uint32_t>> parked_keys;
		for (const project::BackedParamKey& entry : song.project.backed_params.keys_of(*id)) {
			if (entry.clip_id && parked(song, owner, *entry.clip_id)) {
				parked_keys.push_back(entry.clip_id);
			}
		}
		for (const std::optional<uint32_t>& clip : parked_keys) {
			song.project.backed_params.remove(*id, clip,
			                                  deluge::edits::sink<deluge::project::BackedParamRecords>(song.project));
		}
	}
	// MIDI clips' parked CC lanes
	for (InstrumentClip* clip : InstrumentClips::everywhere(&song)) {
		clip->midi_lanes_parked_ = false;
	}
}

bool has_params(::Song& song, const ParamOwner& owner) {
	if (ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	    clipless != nullptr && clipless->containsAnyMainParamCollections()) {
		return true;
	}
	const bool backed = std::holds_alternative<Drum*>(owner)
	                        ? deluge::bridge::held_params(std::get<Drum*>(owner), nullptr) != nullptr
	                        : deluge::bridge::held_params(std::get<Output*>(owner), nullptr) != nullptr;
	if (backed) {
		return true;
	}
	const std::optional<project::OwnerId> id = owner_id(owner);
	if (!id) {
		return false;
	}
	return song.project.backed_params.holds_owner(*id);
}

void copy_lanes(project::Song& project, const ParamOwnerKey& from, const ParamOwnerKey& to) {
	const project::DocParamManager* source = read_tree_slot(project, from);
	if (source == nullptr) {
		return;
	}
	project::DocParamManager copy = *source; // allocated before the slot is touched
	copy.expression.reset();                 // a clip's expression set is its own, never moved with its lanes
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	tree_slot(project, to) = std::move(copy);
}

void for_each_tree_manager(::Song& song, deluge::base::function_ref<void(const ParamOwnerKey&, ParamManager&)> visit) {
	const auto frame = [&](const ParamOwner& owner, const Clip* clip, ParamManager& manager) {
		if (!manager.containsAnyMainParamCollections()) {
			return;
		}
		if (const std::optional<ParamOwnerKey> key = tree_key_for(owner, clip)) {
			visit(*key, manager);
		}
	};
	for (Clip* clip : AllClips::everywhere(&song)) {
		if (clip->output == nullptr) {
			continue;
		}
		frame(clip->output, clip, clip->paramManager);
		if (clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			if (row.drum != nullptr) {
				frame(row.drum, clip, row.params());
			}
		}
	}
	const auto frame_output = [&](Output& output) {
		frame(&output, nullptr, output.clipless_slot());
		if (output.type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND) {
					frame(drum, nullptr, static_cast<SoundDrum*>(drum)->clipless_slot());
				}
			}
		}
	};
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		frame_output(*output);
	}
	for (Output* output : song.live.parked.parked()) {
		frame_output(*output);
	}
}

void frame_all_by_owner(::Song& song) {
	for_each_tree_manager(
	    song, [&](const ParamOwnerKey& key, ParamManager& manager) { frame_by_owner(song.project, key, manager); });
}

void rebase_all_to_owner(::Song& song) {
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	for_each_tree_manager(
	    song, [&](const ParamOwnerKey& key, ParamManager& manager) { rebase_to_owner(song.project, key, manager); });
}

} // namespace deluge::bridge
