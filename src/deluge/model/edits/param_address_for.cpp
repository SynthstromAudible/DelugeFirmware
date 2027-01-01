#include "model/edits/param_address_for.h"
#include "definitions.h"
#include "model/edits/write_recorder.h"
#include "model/lane_owner.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/param_tree.h"

#include "definitions_cxx.hpp" // ALPHA_OR_BETA_VERSION
#include "memory/heaps.h"      // onRenderTier
#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_projection.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::edits {

#if ALPHA_OR_BETA_VERSION
uint32_t docFallbackHits = 0;
uint32_t lazyIdMisses = 0;
#endif

namespace {
/// The output or sound drum whose own param manager @p owner is, as an owner with no clip: an arranger row's backed-up
/// params, named by the stack's owner alone.
std::optional<deluge::project::ParamAddress> backedOwnerOf(::Song& song, const deluge::model::LaneOwner& owner) {
	if (deluge::model::is_none(owner)) {
		return std::nullopt;
	}
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (deluge::model::owner_of(*output) == owner) {
			const std::optional<uint32_t> id = output->id();
			return id ? std::optional{deluge::project::ParamAddress{.owner = deluge::project::OwnerId::instrument(*id)}}
			          : std::nullopt;
		}
		if (output->type != OutputType::KIT) {
			continue;
		}
		for (Drum* drum : static_cast<Kit*>(output)->drums()) {
			if (deluge::model::owner_of(*drum) == owner) {
				const std::optional<uint32_t> id = drum->id();
				return id ? std::optional{deluge::project::ParamAddress{.owner = deluge::project::OwnerId::drum(*id)}}
				          : std::nullopt;
			}
		}
	}
	return std::nullopt;
}
} // namespace

std::optional<deluge::project::ParamAddress> ownerAddressAt(::Song* song, TimelineCounter* timeline,
                                                            const deluge::model::LaneOwner& owner, NoteRow* row) {
	return ownerAddressFor(
	    deluge::bridge::LaneTarget{.song = song,
		                           .timeline = timeline,
		                           .note_row_id = row != nullptr && row->drum == nullptr ? row->y() : 0,
		                           .note_row = row,
		                           .owner = owner});
}

std::optional<deluge::project::ParamAddress> ownerAddressFor(const deluge::bridge::LaneTarget& lane) {
	if (lane.song == nullptr) {
		return std::nullopt;
	}
	TimelineCounter* tc = lane.timeline;
	if (tc == nullptr) {
		// The render plays no backed-up params, and must not walk the output lists the interaction tier edits.
		return deluge::memory::onRenderTier() ? std::nullopt : backedOwnerOf(*lane.song, lane.owner);
	}
	if (tc == static_cast<TimelineCounter*>(lane.song)) {
		return deluge::project::ParamAddress{.owner = deluge::project::OwnerId::song()};
	}
	// Song and Clip are the only TimelineCounters, so a non-song tc is a Clip. A set noteRow is a kit row's drum
	// (OwnerId::drum, any drum type) or a melodic clip's note row (OwnerId::note_row); else a synth or kit clip's own
	// params are its instrument's (OwnerId::instrument(output)); else an audio, MIDI or CV clip owns its params
	// (OwnerId::clip). The builders always set noteRow explicitly (addNoteRow(0, nullptr) for no row), never stale.
	// Each dimension (clip, output, drum) is addressed by its durable id; a missing id leaves no address.
	Clip* clip = static_cast<Clip*>(tc);
	const std::optional<uint32_t> clipId = clip->id();
	if (!clipId) {
		return std::nullopt;
	}
	if (NoteRow* noteRow = lane.note_row) {
		if (noteRow->drum == nullptr) {
			// A melodic clip's note row: its MPE lanes, named by the clip and the row's note.
			return deluge::project::ParamAddress{.owner =
			                                         deluge::project::OwnerId::note_row(*clipId, lane.note_row_id)};
		}
		const std::optional<uint32_t> drumId = noteRow->drum->id();
		return drumId ? std::optional{deluge::project::ParamAddress{.owner = deluge::project::OwnerId::drum(*drumId),
		                                                            .clip_id = clipId}}
		              : std::nullopt;
	}
	if (clip->type == ClipType::INSTRUMENT && clip->output != nullptr
	    && (clip->output->type == OutputType::SYNTH || clip->output->type == OutputType::KIT)) {
		const std::optional<uint32_t> outId = clip->output->id();
		return outId ? std::optional{deluge::project::ParamAddress{
		                   .owner = deluge::project::OwnerId::instrument(*outId), .clip_id = clipId}}
		             : std::nullopt;
	}
	if (clip->type == ClipType::AUDIO
	    || (clip->type == ClipType::INSTRUMENT && clip->output != nullptr
	        && (clip->output->type == OutputType::MIDI_OUT || clip->output->type == OutputType::CV))) {
		// An audio clip's own params, a MIDI clip's CC automation, a MIDI or CV clip's expression: CLIP owners keyed
		// by the clip's durable id.
		return deluge::project::ParamAddress{.owner = deluge::project::OwnerId::clip(*clipId)};
	}
	return std::nullopt;
}

std::optional<deluge::project::ParamAddress> ownerAddressFor(const ModelStackWithThreeMainThings& modelStack) {
	// A kit slot's stack (the render's) names no row: it would resolve to the kit's own address, not the drum's
	deluge::contract::check(!modelStack.isKitSlot(), "KSLT"_f);
	return ownerAddressFor(deluge::bridge::LaneTarget{.song = modelStack.song,
	                                                  .timeline = modelStack.getTimelineCounterAllowNull(),
	                                                  .note_row_id = modelStack.noteRowId,
	                                                  .note_row = modelStack.getNoteRowAllowNull(),
	                                                  .owner = modelStack.owner});
}

// The owner classification of ModelStackWithAutoParam::doc(), so an Edit or an undo record can name the lane by a
// stable ParamAddress. The `kind` carried into the address is the ModelStack's threaded param Kind; an ALPHA
// safety-net assert checks it matches the collection's own getParamKind().
std::optional<deluge::project::ParamAddress> addressFor(const deluge::bridge::LaneTarget& lane) {
	const std::optional<deluge::project::ParamAddress> owner = ownerAddressFor(lane);
	if (!owner) {
		return std::nullopt;
	}
#if ALPHA_OR_BETA_VERSION
	// Safety net for the threaded `kind`: every ModelStack builder that sets paramCollection must set kind to
	// match. A mismatch means a builder (or the oracle stub) missed it — catch it loudly before it mis-resolves a
	// ParamAddress against the wrong tree entry.
	deluge::contract::check(!(lane.collection != nullptr && lane.kind != lane.collection->getParamKind()), "DkND"_f);
#endif
	return deluge::bridge::addressOf(owner->owner, lane.kind, lane.param_id, owner->clip_id);
}

std::optional<deluge::project::ParamAddress> addressFor(const ModelStackWithAutoParam& modelStack) {
	return addressFor(deluge::bridge::target_of(modelStack, std::nullopt));
}

namespace {
// The DocParamManager for `address` in the project tree, creating an empty entry if absent. Only the CLIP /
// INSTRUMENT / DRUM owner kinds reach here (SONG is always resolvable, so relocateAndResolve returns early for it).
deluge::project::DocParamManager* managerForAddress(deluge::project::Song& proj,
                                                    const deluge::project::ParamAddress& address) {
	switch (address.owner.kind) {
	case deluge::project::OwnerId::Kind::CLIP:
		return &proj.clip_params.write(address.owner.id, deluge::edits::sink<deluge::project::ClipParamRecords>(proj));
	case deluge::project::OwnerId::Kind::INSTRUMENT:
	case deluge::project::OwnerId::Kind::DRUM:
		return &proj.backed_params.write(address.owner, address.clip_id,
		                                 deluge::edits::sink<deluge::project::BackedParamRecords>(proj));
	case deluge::project::OwnerId::Kind::SONG:
	case deluge::project::OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}
// The DocParamManager for `address` if the project tree holds one; creates nothing.
deluge::project::DocParamManager* existingManagerForAddress(deluge::project::Song& proj,
                                                            const deluge::project::ParamAddress& address) {
	switch (address.owner.kind) {
	case deluge::project::OwnerId::Kind::CLIP:
		return proj.clip_params.writable(address.owner.id,
		                                 deluge::edits::sink<deluge::project::ClipParamRecords>(proj));
	case deluge::project::OwnerId::Kind::INSTRUMENT:
	case deluge::project::OwnerId::Kind::DRUM:
		return proj.backed_params.writable(address.owner, address.clip_id,
		                                   deluge::edits::sink<deluge::project::BackedParamRecords>(proj));
	case deluge::project::OwnerId::Kind::SONG:
	case deluge::project::OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}
// The DocParamManager for `address` if the project tree holds one, to read: it copies none a step holds.
const deluge::project::DocParamManager* managerToRead(const deluge::project::Song& proj,
                                                      const deluge::project::ParamAddress& address) {
	switch (address.owner.kind) {
	case deluge::project::OwnerId::Kind::CLIP:
		return proj.clip_params.find(address.owner.id);
	case deluge::project::OwnerId::Kind::INSTRUMENT:
	case deluge::project::OwnerId::Kind::DRUM:
		return proj.backed_params.find(address.owner, address.clip_id);
	case deluge::project::OwnerId::Kind::SONG:
	case deluge::project::OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}
// The tree key of `address`'s manager (the one managerForAddress makes): a clip's, or an instrument's or drum's.
deluge::bridge::ParamOwnerKey treeKeyFor(const deluge::project::ParamAddress& address) {
	if (address.owner.kind == deluge::project::OwnerId::Kind::CLIP) {
		return deluge::project::ClipId{address.owner.id};
	}
	return deluge::project::BackedParamKey{.owner = address.owner, .clip_id = address.clip_id};
}
} // namespace

deluge::project::DocParamManager* tree_manager_at(deluge::project::Song& proj,
                                                  const deluge::project::ParamAddress& address) {
	return existingManagerForAddress(proj, address);
}

deluge::project::DocAutoParam* relocateAndResolve(const deluge::bridge::LaneTarget& lane) {
	if (lane.song == nullptr) {
		return nullptr;
	}
	TimelineCounter* tc = lane.timeline;
	// A runtime owner is always a Clip (or its NoteRow's drum). The song-global tier is bound at load and never
	// reaches here; a null tc has no owner to relocate.
	if (tc == nullptr || tc == static_cast<TimelineCounter*>(lane.song)) {
		return nullptr;
	}
	deluge::project::Song& proj = lane.song->project;
	Clip* clip = static_cast<Clip*>(tc);
	NoteRow* noteRow = lane.note_row;

	// Every owner has its id from when a song adopted it (Song::adoptOutput, Song::adoptDrum); one without is not this
	// song's to address.
	const bool unnamed = noteRow != nullptr
	                         ? noteRow->drum != nullptr && !noteRow->drum->id().has_value()
	                         : clip->type == ClipType::INSTRUMENT && clip->output != nullptr
	                               && (clip->output->type == OutputType::SYNTH || clip->output->type == OutputType::KIT)
	                               && !clip->output->id().has_value();
	if (unnamed) {
#if ALPHA_OR_BETA_VERSION
		lazyIdMisses++;
#endif
		return nullptr;
	}

	std::optional<deluge::project::ParamAddress> address = addressFor(lane);
	if (!address.has_value() || address->owner.kind == deluge::project::OwnerId::Kind::NOTE_ROW) {
		return nullptr; // no tree slot: a melodic note row's lanes stay in its own expression set
	}

	// Relocate the TOUCHED collection's engine store into its tree slot, as load does. Only
	// this collection moves; the owner's other collections relocate on their own first touch (each is an independent
	// slot / seed of the same (owner, clip) DocParamManager). Guarded by the slot being empty (a fresh owner just
	// created by getOrCreate) so an already-relocated collection is never double-moved.
	//
	// Whatever allocates or copies is done first, outside any section: the CC lanes' copy, and an engine set's own
	// store. The section holds only what the render resolves through: the store map's insert, then the move or
	// assignment into the slot and the rebind, so it sees the owner wholly before or wholly after. The render itself
	// never relocates (ModelStackWithAutoParam::doc()).
	ParamCollection* pc = lane.collection;
#if ALPHA_OR_BETA_VERSION
	// Every clip's manager is bound to its tree key when it is made (bridge::bind_to_tree); a clip's collection found
	// unbound here is one a make path missed. An expression set is made on demand (MPE input, with no owner in hand)
	// and binds here on its first touch.
	deluge::contract::check(!(!pc->domStoreIsExternal() && !deluge::bridge::binds_on_first_touch(*pc)), "PBND"_f);
#endif
	const bool isCable = deluge::bridge::isCableCollection(lane.collection);
	const bool isMidi = !isCable && address->space == deluge::project::ParamSpace::MIDI_CC;
	auto* midi = isMidi ? static_cast<MIDIParamCollection*>(pc) : nullptr;
	auto* set = (!isCable && !isMidi) ? static_cast<ParamSet*>(pc) : nullptr;
	std::vector<deluge::project::DocMidiParam> midiLanes;
	if (midi != nullptr && midi->domMidi() == nullptr) {
		midiLanes = deluge::bridge::toDocMidiParams(*midi);
	}
	if (set != nullptr) {
		const deluge::project::DocParamManager* existing = managerToRead(proj, *address);
		if (existing == nullptr || !deluge::bridge::storeFor(*existing, set->getParamKind())->has_value()) {
			set->bindDomStore(); // ensure an own store exists to move (idempotent if already bound)
		}
	}

	const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
	deluge::project::DocParamManager* mgr = managerForAddress(proj, *address);
	if (mgr == nullptr) {
		return nullptr;
	}
	const deluge::bridge::ParamStoreHandle handle{.model = &proj, .owner = treeKeyFor(*address)};
	if (isCable) {
		auto* pcs = static_cast<PatchCableSet*>(pc);
		if (!pcs->depthsRelocated()) {
			pcs->relocateDepthsInto(handle);
			pcs->bindCables(handle);
		}
	}
	else if (midi != nullptr) {
		if (midi->domMidi() == nullptr) {
			mgr->midi_params = std::move(midiLanes);
			midi->bindTreeMidi(handle);
			midi->setBaselineOwner(nullptr, {}); // a copy over baseline 0, which the rebase below converts
		}
	}
	else {
		std::optional<deluge::project::DocParamSet>& slot = *deluge::bridge::storeFor(*mgr, set->getParamKind());
		if (!slot.has_value()) {
			slot = std::move(*set->domStore()); // move the engine set's own store into the tree slot
			set->bindTreeStore(handle);         // rebind the engine set at the tree copy
		}
	}
	// The relocated lanes become offsets from their owner's baselines, as at every bind
	const std::optional<deluge::project::OwnerId> owner =
	    deluge::project::baseline_owner_of(proj, deluge::project::OwnerKey::of(*address));
	pc->rebaseTo(owner ? &proj : nullptr, owner.value_or(deluge::project::OwnerId{}));
	return proj.resolve_param(*address, deluge::edits::recorder());
}

deluge::project::DocAutoParam* relocateAndResolve(const ModelStackWithAutoParam& modelStack) {
	return relocateAndResolve(deluge::bridge::target_of(modelStack, std::nullopt));
}

} // namespace deluge::edits
