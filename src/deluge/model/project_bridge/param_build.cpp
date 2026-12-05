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

#include "arp/params.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/fx/chain_params.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_backup.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "project/song.h"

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
		if (const Error error = into.setupUnpatched(arp::Owner::KIT); error != Error::NONE) {
			return error;
		}
		model::initGlobalParams(&into);
		return Error::NONE;
	case Shape::MIDI:
		return into.setupMIDI();
	case Shape::CV:
		return into.setupArpOnly(arp::Owner::CLIP);
	case Shape::DRUM_ARP:
		return into.setupArpOnly(arp::Owner::ROW);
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
bool build_cables(project::DocParamManager& slot, PatchCableSet& cables) {
	for (const project::DocCable& cable : slot.cables) {
		synth::CableTarget target;
		PatchSource source;
		PatchCableSet::dissectParamId(cable.depth.value, &target, &source);
		if (cables.appendCable({source, target, static_cast<synth::CablePolarity>(cable.polarity)}) == nullptr) {
			return false;
		}
	}
	cables.bindDepthsExternal(slot.cable_depths);
	cables.relocateRecordsInto(slot.cables);
	for (int32_t c = 0; c < cables.numPatchCables; c++) {
		cables.patchCables[c].param.playBase(*cables.docForParam(c)); // its flags are set by the patching's compile
	}
	return true;
}

/// Make @p midi's CCs the ones @p slot names, reading their lanes there. False when out of memory.
bool build_ccs(project::DocParamManager& slot, MIDIParamCollection& midi) {
	for (const project::DocMidiParam& cc : slot.midi_params) {
		if (midi.params.getOrCreateParamFromCC(cc.cc, cc.param.current_value) == nullptr) {
			return false;
		}
	}
	midi.bindDomMidiExternal(&slot.midi_params);
	for (int32_t i = 0; i < std::ssize(midi.params); i++) {
		midi.params[i].param.playBase(*midi.docForParam(i)); // the collection keeps no per-CC flags
	}
	return true;
}

/// Bind @p set to its store in @p slot as it stands there, or, when the slot holds none, make the set's defaults the
/// slot's store.
void bind_set(project::DocParamManager& slot, ParamSet& set, ParamCollectionSummary& summary) {
	std::optional<project::DocParamSet>* store = storeFor(slot, set.getParamKind());
	if (store == nullptr) {
		return;
	}
	if (store->has_value()) {
		set.bindDomStoreExternal(&**store);
		set.projectFromStoreAfterRead(&summary);
		return;
	}
	set.bindDomStore();
	*store = *set.domStore();
	set.bindDomStoreExternal(&**store);
}

} // namespace

bool build_from_model(project::Song& project, const ParamOwner& owner, const ParamOwnerKey& key,
                      ParamManagerForTimeline& into) {
	if (setup(shape_of(owner), into) != Error::NONE) {
		into.destructAndForgetMainParamCollections();
		return false;
	}
	project::DocParamManager& slot = tree_slot(project, key);
	for (ParamCollectionSummary& summary : into.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		bool built = true;
		switch (collection->getParamKind()) {
		case params::Kind::EXPRESSION: // a clip's or a row's own: it stays with the clip, and is never built here
			break;
		case params::Kind::PATCH_CABLE:
			built = build_cables(slot, *static_cast<PatchCableSet*>(collection));
			break;
		case params::Kind::MIDI:
			built = build_ccs(slot, *static_cast<MIDIParamCollection*>(collection));
			break;
		default:
			bind_set(slot, *static_cast<ParamSet*>(collection), summary);
			break;
		}
		if (!built) {
			into.destructAndForgetMainParamCollections();
			return false;
		}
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
	if (const auto* output = std::get_if<Output*>(&owner)) {
		return clip->output != *output || !clip->paramManager.containsAnyMainParamCollections();
	}
	if (clip->type != ClipType::INSTRUMENT) {
		return true;
	}
	for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
		if (row.drum == std::get<Drum*>(owner) && row.paramManager.containsAnyMainParamCollections()) {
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
				if (row.drum == std::get<Drum*>(owner) && row.paramManager.containsAnyMainParamCollections()) {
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
	*clipless_view_flag_of(owner) = false;
	slot->destructAndForgetParamCollections();
	const ParamOwnerKey key{project::BackedParamKey{id, std::nullopt}};
	if (find_tree_slot(project, key) != nullptr) {
		(void)build_from_model(project, owner, key, *slot);
	}
}

} // namespace

void park_params(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& manager) {
	if (!manager.containsAnyMainParamCollections()) {
		return;
	}
	const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip);
	if (!key) {
		// Not adopted yet: the song's backup holds it by the owner itself
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			song.live.param_backup.backUp(*drum, &clip, &manager, false);
		}
		else {
			song.live.param_backup.backUp(std::get<Output*>(owner), &clip, &manager, false);
		}
		return;
	}
	if (!bound_to_tree(manager)) {
		bind_to_tree(song.project, *key, manager); // its lanes, where the next attach finds them
	}
	manager.destructAndForgetMainParamCollections(); // the expression set stays with the clip
	// An owner left with no clip and no clipless set plays its first parked lanes, as main played its first backup
	ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	const std::optional<project::OwnerId> id = owner_id(owner);
	if (clipless == nullptr || clipless->containsAnyMainParamCollections() || !id
	    || std::holds_alternative<project::ClipId>(*key) || any_clip_on(song, owner)) {
		return;
	}
	auto& entries = song.project.backed_params.by_owner;
	for (auto it = entries.lower_bound({*id, std::nullopt}); it != entries.end() && it->first.owner == *id; ++it) {
		if (it->first.clip_id && parked(song, owner, *it->first.clip_id)) {
			if (build_from_model(song.project, owner, ParamOwnerKey{it->first}, *clipless)) {
				*clipless_view_flag_of(owner) = true;
			}
			return;
		}
	}
}

bool take_parked(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& into) {
	// A view of parked lanes is no clipless set: a clip attaching to the owner ends it
	if (ParamManagerForTimeline* view = clipless_slot_of(owner); view != nullptr && *clipless_view_flag_of(owner)) {
		view->destructAndForgetParamCollections();
		*clipless_view_flag_of(owner) = false;
	}
	const std::optional<ParamOwnerKey> key = tree_key_for(owner, &clip);
	const std::optional<project::OwnerId> id = owner_id(owner);
	const bool adopted = std::holds_alternative<Drum*>(owner)
	                         ? std::get<Drum*>(owner)->docDrum_ != nullptr && id.has_value()
	                         : std::get<Output*>(owner)->docOutput_ != nullptr && id.has_value();
	if (!key || !adopted) {
		// Not adopted yet: the song's backup first (its pending sets, then its clipless set), as main took it, so an
		// owner handed another's id before adoption takes its own params, not that one's parked lanes
		ParamManager* taken = nullptr;
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			taken = song.live.param_backup.getPreferablyWithClip(*drum, &clip, &into);
		}
		else {
			taken = song.live.param_backup.getPreferablyWithClip(std::get<Output*>(owner), &clip, &into);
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
	// A set a load parked in the song's backup for this clip (until loads park in the model)
	const auto from_backup = [&](bool exact) {
		ParamManager* taken = nullptr;
		if (const auto* drum = std::get_if<Drum*>(&owner)) {
			taken = exact ? song.live.param_backup.getForExactClip(*drum, &clip, &into)
			              : song.live.param_backup.getPreferablyWithClip(*drum, &clip, &into);
		}
		else {
			taken = exact ? song.live.param_backup.getForExactClip(std::get<Output*>(owner), &clip, &into)
			              : song.live.param_backup.getPreferablyWithClip(std::get<Output*>(owner), &clip, &into);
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
	if (find_tree_slot(song.project, *key) != nullptr && parked(song, owner, clip.id())) {
		return build_from_model(song.project, owner, *key, into);
	}
	// The owner's clipless set, moved in (an audio clip's lanes are its own: it takes no other's). A view of parked
	// lanes is no clipless set: it goes, and the parked lanes are taken below.
	ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	if (clipless != nullptr && clipless->containsAnyMainParamCollections()) {
		into.receive(*clipless); // the clip keeps its own expression set if it has one, as main's steal did
		bind_to_tree(song.project, *key, into);
		if (id) {
			song.project.backed_params.remove(*id, std::nullopt); // taken, as main's backup let it go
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
	auto& entries = song.project.backed_params.by_owner;
	for (auto it = entries.lower_bound({*id, std::nullopt}); it != entries.end() && it->first.owner == *id; ++it) {
		if (!it->first.clip_id || *it->first.clip_id == clip.id() || !parked(song, owner, *it->first.clip_id)) {
			continue;
		}
		const ParamOwnerKey from{it->first};
		copy_lanes(song.project, from, *key);
		song.project.backed_params.remove(*id, it->first.clip_id);
		return build_from_model(song.project, owner, *key, into);
	}
	return false;
}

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
				project::EditGuard guard{project::ModelEdit::PARAM_STORE};
				project.backed_params.getOrCreate(owner, std::nullopt) = std::move(copy);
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
	for (const project::OwnerId& owner : owners) {
		auto& entries = project.backed_params.by_owner;
		{
			project::EditGuard guard{project::ModelEdit::PARAM_STORE};
			auto dropped = entries.extract(project::BackedParamKey{owner, std::nullopt}); // its lanes go after
			auto node = entries.extract(project::BackedParamKey{owner, clipId});
			node.key().clip_id = std::nullopt;
			node.mapped().expression.reset();
			entries.insert(std::move(node)); // re-linked, not moved: a manager bound to it stays bound
		}
		if (owner.kind == project::OwnerId::Kind::INSTRUMENT) {
			if (Output* output = outputWithId(song, owner.id)) {
				rebuild_clipless(project, output, owner);
			}
		}
		else if (Drum* drum = drumWithId(song, owner.id)) {
			rebuild_clipless(project, drum, owner);
		}
	}
	song.live.param_backup.clip_gone(song, clipId); // an owner not adopted yet: its pending backups
}

void for_each_parked(::Song& song, const ParamOwner& owner,
                     deluge::base::function_ref<void(ParamManagerForTimeline&)> visit) {
	const std::optional<project::OwnerId> id = owner_id(owner);
	if (!id) {
		return;
	}
	std::vector<ParamOwnerKey> keys;
	auto& entries = song.project.backed_params.by_owner;
	for (auto it = entries.lower_bound({*id, std::nullopt}); it != entries.end() && it->first.owner == *id; ++it) {
		if (it->first.clip_id && parked(song, owner, *it->first.clip_id)) {
			keys.emplace_back(it->first);
		}
	}
	for (const ParamOwnerKey& key : keys) {
		ParamManagerForTimeline lanes;
		if (build_from_model(song.project, owner, key, lanes)) {
			visit(lanes);
		}
	}
}

bool has_params(::Song& song, const ParamOwner& owner) {
	if (ParamManagerForTimeline* clipless = clipless_slot_of(owner);
	    clipless != nullptr && clipless->containsAnyMainParamCollections()) {
		return true;
	}
	const bool backed =
	    std::holds_alternative<Drum*>(owner)
	        ? song.live.param_backup.getPreferablyWithClip(std::get<Drum*>(owner), nullptr) != nullptr
	        : song.live.param_backup.getPreferablyWithClip(std::get<Output*>(owner), nullptr) != nullptr;
	if (backed) {
		return true;
	}
	const std::optional<project::OwnerId> id = owner_id(owner);
	if (!id) {
		return false;
	}
	auto& entries = song.project.backed_params.by_owner;
	const auto it = entries.lower_bound({*id, std::nullopt});
	return it != entries.end() && it->first.owner == *id;
}

void copy_lanes(project::Song& project, const ParamOwnerKey& from, const ParamOwnerKey& to) {
	const project::DocParamManager* source = find_tree_slot(project, from);
	if (source == nullptr) {
		return;
	}
	project::DocParamManager copy = *source; // allocated before the slot is touched
	project::EditGuard guard{project::ModelEdit::PARAM_STORE};
	tree_slot(project, to) = std::move(copy);
}

} // namespace deluge::bridge
