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

#include "model/project_bridge/param_stack.h"

#include "definitions_cxx.hpp"
#include "model/edits/cable_model.h"
#include "model/fx/stutter_gesture.h"
#include "model/lane_owner.h"
#include "model/project_bridge/param_held.h"
#include "modulation/patch/patch_cable.h"
#include "plugin/types/param.h"
#include "processing/players/playing_value.h"
#include "project/baselines.h"

#include "instruments/classic/cables.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit_cable.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/param_address_for.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/players/active_clip_sets.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/backed_params.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "ui/controls/knob_focus.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::bridge {

namespace params = deluge::modulation::params;

namespace {

std::atomic<uint32_t> g_resolverStackBuilds{0};

/// What an address's owner is, for which params it holds.
enum class Holder : uint8_t {
	NONE,
	SOUND,      ///< a synth or a sound drum: patched and unpatched params, cables, expression
	EFFECTABLE, ///< a kit's own effects, an audio clip or the song: global unpatched params
	MIDI_CLIP,  ///< a MIDI clip: its CC lanes and its expression
	NOTE_CLIP,  ///< a CV clip, a MIDI or gate drum's row, a melodic note row: its expression only
};

/// An address's owner as the resolver finds it, with no engine stack: what holds its params (its clip or the song, its
/// row, its param manager) and how. Its owner is typed once found (lane_owner_of).
struct Holding {
	::Song* song{nullptr};
	/// The clip, or the song for the song's own params; null for an owner's backed-up params.
	::TimelineCounter* timeline{nullptr};
	int32_t note_row_id{0};
	::NoteRow* note_row{nullptr};
	::ParamManager* manager{nullptr};
	Holder holder{Holder::NONE};
	LaneOwner owner;

	[[nodiscard]] bool found() const { return manager != nullptr; }

	/// This owner as a lane with no collection or param, at @p address.
	[[nodiscard]] LaneTarget lane(std::optional<project::ParamAddress> address) const {
		return LaneTarget{.address = address,
		                  .song = song,
		                  .timeline = timeline,
		                  .note_row_id = note_row_id,
		                  .note_row = note_row,
		                  .owner = owner,
		                  .engine_manager = manager};
	}
};

/// The engine stack of @p holding's owner, built in @p memory, for engine code that takes one (making a take or a
/// cable, grabbing a region's values, a sound's flags). Counted: a resolve builds none.
ModelStackWithThreeMainThings* stack_of_holding(const Holding& holding, void* memory) {
	g_resolverStackBuilds.fetch_add(1, std::memory_order_relaxed);
	return owner_stack_of(holding.lane(std::nullopt), memory);
}

/// @p holding's lane @p id in the collection @p summary holds, found and never made; none where it holds none.
std::optional<LaneTarget> laneIn(const Holding& holding, ParamCollectionSummary* summary, int32_t id,
                                 const project::ParamAddress& address) {
	if (summary == nullptr || summary->paramCollection == nullptr) {
		return std::nullopt;
	}
	AutoParam* found = summary->paramCollection->findAutoParam(id);
	if (found == nullptr) {
		return std::nullopt;
	}
	LaneTarget lane = holding.lane(address);
	lane.collection = summary->paramCollection;
	lane.summary = summary;
	lane.kind = paramKindOf(summary->paramCollection);
	lane.param_id = id;
	lane.auto_param = found;
	return lane;
}

/// @p holding's param @p id in the first of @p kinds whose collection holds it; none where it holds none.
std::optional<LaneTarget> paramIn(const Holding& holding, plugin::ParamId id, std::initializer_list<params::Kind> kinds,
                                  const project::ParamAddress& address) {
	for (const params::Kind kind : kinds) {
		const std::optional<int32_t> index = runtimeIndexOf(kind, id);
		if (!index) {
			continue;
		}
		if (!holding.manager->containsAnyParamCollectionsIncludingExpression()) {
			return std::nullopt;
		}
		return laneIn(holding,
		              kind == params::Kind::Patched ? holding.manager->getPatchedParamSetSummary()
		                                            : holding.manager->getUnpatchedParamSetSummary(),
		              *index, address);
	}
	return std::nullopt;
}

/// The cable of @p holding's sound at depth @p depth, made where @p create allows (recorded through the mod matrix,
/// which takes the owner's stack); none where the sound has no cable set or the cable is neither held nor made.
std::optional<LaneTarget> cableIn(const Holding& holding, plugin::ParamId depth, bool create,
                                  const project::ParamAddress& address) {
	if (holding.manager->getPatchCableSetAllowJibberish() == nullptr) {
		return std::nullopt;
	}
	ParamCollectionSummary* summary = holding.manager->getPatchCableSetSummary();
	const auto id = static_cast<int32_t>(cableWordOf(depth));
	if (std::optional<LaneTarget> found = laneIn(holding, summary, id, address); found || !create) {
		return found;
	}
	if (summary->paramCollection == nullptr) {
		return std::nullopt;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* made = summary->paramCollection->getAutoParamFromId(
	    stack_of_holding(holding, memory)->addParamCollectionAndId(summary->paramCollection, summary, id), true);
	return made != nullptr && made->autoParam != nullptr ? laneIn(holding, summary, id, address) : std::nullopt;
}

/// @p holding's CC lane @p cc, made where @p create allows; none where it holds no CC collection.
std::optional<LaneTarget> ccIn(const Holding& holding, int32_t cc, bool create, const project::ParamAddress& address) {
	ParamCollectionSummary* summary = holding.manager->getMIDIParamCollectionSummary();
	if (summary == nullptr || summary->paramCollection == nullptr) {
		return std::nullopt;
	}
	if (create && summary->paramCollection->findAutoParam(cc) == nullptr && holding.song != nullptr) {
		// A thin forward to the model edit (decision 5): the CC joins the clip's list, recorded in the open Action,
		// and the collection takes it at once. An owner with no MIDI clip in the song gets none.
		(void)edits::midi_ccs::ensure(*holding.song,
		                              project::ParamAddress{.owner = address.owner, .clip_id = address.clip_id},
		                              static_cast<uint8_t>(cc));
	}
	return laneIn(holding, summary, cc, address);
}

/// The holder of @p address's owner in @p song: the clip by id, the output or drum by id, the drum's note row in that
/// clip. Its owner is not typed yet (holdingAt types it).
Holding holding_at_untyped(::Song& song, const project::ParamAddress& address) {
	using Kind = project::OwnerId::Kind;
	if (address.owner.kind == Kind::SONG) {
		return {.song = &song, .timeline = &song, .manager = &song.paramManager, .holder = Holder::EFFECTABLE};
	}
	if (address.owner.kind == Kind::CLIP) {
		::Clip* clip = song.clipForId(address.owner.id);
		if (clip == nullptr || clip->output == nullptr) {
			return {};
		}
		if (clip->type == ClipType::AUDIO) {
			return {.song = &song, .timeline = clip, .manager = &clip->paramManager, .holder = Holder::EFFECTABLE};
		}
		if (clip->type == ClipType::INSTRUMENT && clip->output->type == OutputType::MIDI_OUT) {
			return {.song = &song, .timeline = clip, .manager = &clip->paramManager, .holder = Holder::MIDI_CLIP};
		}
		if (clip->type == ClipType::INSTRUMENT && clip->output->type == OutputType::CV) {
			return {.song = &song, .timeline = clip, .manager = &clip->paramManager, .holder = Holder::NOTE_CLIP};
		}
		return {};
	}
	if (address.owner.kind == Kind::NOTE_ROW) {
		::Clip* clip = song.clipForId(address.owner.id);
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output == nullptr
		    || clip->output->type == OutputType::KIT) {
			return {};
		}
		int32_t noteRowIndex = 0;
		::NoteRow* noteRow = static_cast<::InstrumentClip*>(clip)->getNoteRowForYNote(address.owner.row, &noteRowIndex);
		if (noteRow == nullptr) {
			return {};
		}
		return {.song = &song,
		        .timeline = clip,
		        .note_row_id = address.owner.row,
		        .note_row = noteRow,
		        .manager = &noteRow->params(),
		        .holder = Holder::NOTE_CLIP};
	}
	if (!address.clip_id) {
		return {};
	}
	::Clip* clip = song.clipForId(*address.clip_id);
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
		return {};
	}
	auto* instrumentClip = static_cast<::InstrumentClip*>(clip);
	::Output* output = clip->output;
	if (address.owner.kind == Kind::INSTRUMENT) {
		if (output->id() != address.owner.id
		    || (output->type != OutputType::SYNTH && output->type != OutputType::KIT)) {
			return {};
		}
		return {.song = &song,
		        .timeline = clip,
		        .manager = &instrumentClip->paramManager,
		        .holder = output->type == OutputType::SYNTH ? Holder::SOUND : Holder::EFFECTABLE};
	}
	if (address.owner.kind == Kind::DRUM && output->type == OutputType::KIT) {
		::Drum* drum = song.drumForId(address.owner.id);
		if (drum == nullptr) {
			return {};
		}
		int32_t noteRowIndex = 0;
		::NoteRow* noteRow = instrumentClip->getNoteRowForDrum(drum, &noteRowIndex);
		if (noteRow == nullptr) {
			return {};
		}
		return {.song = &song,
		        .timeline = clip,
		        .note_row_id = noteRowIndex,
		        .note_row = noteRow,
		        .manager = &noteRow->params(),
		        .holder = drum->type == DrumType::SOUND ? Holder::SOUND : Holder::NOTE_CLIP};
	}
	return {};
}

/// @p address's param in @p holding, made where @p create allows: a MIDI CC lane, an expression lane and the set that
/// holds it, and, where @p make_cable allows too, a cable (with its source's default polarity).
std::optional<LaneTarget> paramInHolding(const Holding& holding, const project::ParamAddress& address, bool create,
                                         bool make_cable) {
	if (!holding.found()) {
		return std::nullopt;
	}
	switch (address.space) {
	case project::ParamSpace::ENGINE:
		if (holding.holder == Holder::SOUND) {
			return instruments::classic::is_cable_depth(address.id)
			           ? cableIn(holding, address.id, create && make_cable, address)
					   : paramIn(holding, address.id, {params::Kind::Patched, params::Kind::UnpatchedSound}, address);
		}
		return holding.holder == Holder::EFFECTABLE
		           ? paramIn(holding, address.id, {params::Kind::UnpatchedGlobal}, address)
				   : std::nullopt;
	case project::ParamSpace::MIDI_CC:
		return holding.holder == Holder::MIDI_CLIP
		           ? ccIn(holding, static_cast<int32_t>(address.id.value), create, address)
				   : std::nullopt;
	case project::ParamSpace::EXPRESSION:
		if (holding.holder != Holder::MIDI_CLIP && holding.holder != Holder::SOUND
		    && holding.holder != Holder::NOTE_CLIP) {
			return std::nullopt;
		}
		if (create) {
			(void)holding.manager->ensureExpressionParamSetExists(address.owner.kind == project::OwnerId::Kind::DRUM);
		}
		return laneIn(holding, holding.manager->getExpressionParamSetSummary(), static_cast<int32_t>(address.id.value),
		              address);
	case project::ParamSpace::ARP:
		// Whoever holds an arp holds its set; the song and an audio clip hold none.
		return laneIn(holding, holding.manager->getArpParamSetSummary(), static_cast<int32_t>(address.id.value),
		              address);
	}
	return std::nullopt;
}

/// The clip a write or a read of @p clip lands in while the arrangement records it: its take, which a write makes
/// (cloning @p clip once) and a read only follows; else @p clip itself.
::Clip* takeOf(::Song& song, ::Clip& clip, bool make) {
	if (playbackHandler.recording != RecordingMode::ARRANGEMENT || !playbackHandler.isEitherClockActive()
	    || clip.isArrangementOnlyClip() || !song.isClipActive(&clip) || clip.output == nullptr) {
		return &clip;
	}
	::Clip* active = clip.output->getActiveClip();
	if (active != nullptr && active->beingRecordedFromClip == &clip) {
		return active;
	}
	if (!make) {
		return &clip;
	}
	// Cloning the clip for the take takes its stack
	g_resolverStackBuilds.fetch_add(1, std::memory_order_relaxed);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, &song)->addTimelineCounter(&clip);
	(void)clip.possiblyCloneForArrangementRecording(stack);
	return static_cast<::Clip*>(stack->getTimelineCounter());
}

/// @p address with its clip moved to @p clip: an INSTRUMENT or DRUM owner's clip id, or a CLIP or NOTE_ROW owner's own.
project::ParamAddress inClip(project::ParamAddress address, const ::Clip& clip) {
	if (address.owner.kind == project::OwnerId::Kind::CLIP || address.owner.kind == project::OwnerId::Kind::NOTE_ROW) {
		address.owner.id = clip.id();
	}
	else {
		address.clip_id = clip.id();
	}
	return address;
}

/// The holder of an INSTRUMENT or DRUM owner with no clip: its backed-up params, which an arranger row edits. Its owner
/// is not typed yet (backedHolding types it).
Holding backed_holding_untyped(::Song& song, const project::ParamAddress& address) {
	using Kind = project::OwnerId::Kind;
	if (address.owner.kind == Kind::DRUM) {
		::Drum* drum = song.drumForId(address.owner.id);
		if (drum == nullptr || drum->type != DrumType::SOUND) {
			return {};
		}
		return {.song = &song, .manager = deluge::bridge::held_params(*drum, nullptr), .holder = Holder::SOUND};
	}
	if (address.owner.kind != Kind::INSTRUMENT) {
		return {};
	}
	::Output* output = outputWithId(song, address.owner.id);
	if (output == nullptr) {
		return {};
	}
	switch (output->type) {
	case OutputType::MIDI_OUT:
	case OutputType::CV:
		// A MIDI or CV track's own params are its active clip's.
		return {.song = &song,
		        .manager = output->getParamManager(&song),
		        .holder = output->type == OutputType::MIDI_OUT ? Holder::MIDI_CLIP : Holder::NOTE_CLIP};
	case OutputType::SYNTH:
		return {.song = &song, .manager = deluge::bridge::held_params(*output, nullptr), .holder = Holder::SOUND};
	case OutputType::KIT:
	case OutputType::AUDIO:
		return {.song = &song, .manager = deluge::bridge::held_params(*output, nullptr), .holder = Holder::EFFECTABLE};
	default:
		return {};
	}
}

/// The typed owner of the params @p found names.
LaneOwner lane_owner_of(::Song& song, const project::ParamAddress& address, const Holding& found) {
	using Kind = project::OwnerId::Kind;
	if (!found.found()) {
		return std::monostate{};
	}
	switch (address.owner.kind) {
	case Kind::SONG:
		return &song.live.master_channel;
	case Kind::CLIP:
	case Kind::NOTE_ROW:
		if (::Clip* clip = song.clipForId(address.owner.id); clip != nullptr && clip->output != nullptr) {
			return owner_of(*clip->output);
		}
		return std::monostate{};
	case Kind::INSTRUMENT:
		if (::Output* output = outputWithId(song, address.owner.id)) {
			return owner_of(*output);
		}
		return std::monostate{};
	case Kind::DRUM:
		if (::Drum* drum = song.drumForId(address.owner.id)) {
			return owner_of(*drum);
		}
		return std::monostate{};
	}
	return std::monostate{};
}

/// A found holding with its owner typed; an unfound one as it is (no manager: nothing it names resolves).
Holding typed(::Song& song, const project::ParamAddress& address, Holding found) {
	if (!found.found()) {
		return {};
	}
	found.owner = lane_owner_of(song, address, found);
	return found;
}

/// The holder of @p address's owner in @p song, with its owner typed.
Holding holdingAt(::Song& song, const project::ParamAddress& address) {
	return typed(song, address, holding_at_untyped(song, address));
}

/// The clip @p address names, by its INSTRUMENT/DRUM clip id or its CLIP or NOTE_ROW owner's id; null for none.
::Clip* clipOf(::Song& song, const project::ParamAddress& address) {
	if (address.owner.kind == project::OwnerId::Kind::CLIP || address.owner.kind == project::OwnerId::Kind::NOTE_ROW) {
		return song.clipForId(address.owner.id);
	}
	return address.clip_id ? song.clipForId(*address.clip_id) : nullptr;
}

/// The holder of @p owner: its clip's, or, with no clip, an INSTRUMENT or DRUM owner's backed-up params.
Holding ownerOrBackedHolding(::Song& song, const project::ParamAddress& owner) {
	using Kind = project::OwnerId::Kind;
	return (owner.owner.kind == Kind::INSTRUMENT || owner.owner.kind == Kind::DRUM) && !owner.clip_id
	           ? typed(song, owner, backed_holding_untyped(song, owner))
			   : holdingAt(song, owner);
}

/// @p owner moved to the take the arrangement records its clip into, where there is one; never made here.
project::ParamAddress followingTake(::Song& song, project::ParamAddress owner) {
	if (::Clip* clip = clipOf(song, owner)) {
		owner = inClip(owner, *takeOf(song, *clip, false));
	}
	return owner;
}

} // namespace

uint32_t resolverStackBuilds() {
	return g_resolverStackBuilds.load(std::memory_order_relaxed);
}

std::optional<LaneTarget> lane_at(::Song& song, const project::ParamAddress& address) {
	return paramInHolding(holdingAt(song, address), address, false, false);
}

std::optional<OwnerLane> owner_lane_at(::Song& song, const project::ParamAddress& address) {
	const Holding found = ownerOrBackedHolding(song, address);
	if (!found.found()) {
		return std::nullopt;
	}
	return OwnerLane{.lane = found.lane(address), .holder = std::to_underlying(found.holder)};
}

std::optional<LaneTarget> lane_in(const OwnerLane& owner, const project::ParamAddress& address) {
	const Holding found{.song = owner.lane.song,
	                    .timeline = owner.lane.timeline,
	                    .note_row_id = owner.lane.note_row_id,
	                    .note_row = owner.lane.note_row,
	                    .manager = owner.lane.engine_manager,
	                    .holder = static_cast<Holder>(owner.holder),
	                    .owner = owner.lane.owner};
	return paramInHolding(found, address, false, false);
}

namespace {

/// @brief An edit of a route @p holding's clip plays only as its owner's makes it the clip's own: its cable joins the
/// clip's list, undoably, with the route's polarity, and its lane moves into the model, so what the edit writes is
/// saved. Every writer of a cable's strength comes through here.
/// @return Whether @p address named such a route.
bool adopt_derived(::Song& song, const Holding& holding, const project::ParamAddress& address) {
	if (!holding.found() || holding.holder != Holder::SOUND || address.space != project::ParamSpace::ENGINE
	    || !instruments::classic::is_cable_depth(address.id)) {
		return false;
	}
	PatchCableSet* set = holding.manager->getPatchCableSetAllowJibberish();
	deluge::instruments::classic::patch::CableTarget target;
	PatchSource source = PatchSource::None;
	PatchCableSet::dissectParamId(cableWordOf(address.id), &target, &source);
	if (set == nullptr || set->baselineTable() == nullptr || !set->isDerived(source, target)) {
		return false;
	}
	const project::ParamAddress sound{address.owner, project::ParamSpace::ENGINE, {}, address.clip_id};
	const project::RouteBaseline route = set->baselineTable()->route(set->baselineOwner(), address.id);
	const deluge::instruments::classic::patch::CableRecord adopted{
	    source, target, static_cast<deluge::instruments::classic::patch::CablePolarity>(route.polarity)};
	(void)deluge::edits::cableEditInStep(song, sound, adopted,
	                                     [&] { return edits::cables::add(song, sound, adopted); });
	set->adoptDerivedLane(source, target);
	return true;
}

} // namespace

std::optional<LaneTarget> lane_for_write(::Song& song, project::ParamAddress& address) {
	if (::Clip* clip = clipOf(song, address)) {
		address = inClip(address, *takeOf(song, *clip, true));
	}
	const Holding holding = ownerOrBackedHolding(song, address);
	(void)adopt_derived(song, holding, address);
	return paramInHolding(holding, address, true, true);
}

std::optional<LaneTarget> lane_exact(::Song& song, const project::ParamAddress& address) {
	const Holding holding = ownerOrBackedHolding(song, address);
	(void)adopt_derived(song, holding, address);
	return paramInHolding(holding, address, true, false);
}

std::optional<LaneTarget> lane_exact_found(::Song& song, const project::ParamAddress& address) {
	return paramInHolding(ownerOrBackedHolding(song, address), address, false, false);
}

bool expression_set_missing(::Song& song, const project::ParamAddress& address) {
	if (address.space != project::ParamSpace::EXPRESSION) {
		return false;
	}
	const Holding holding = ownerOrBackedHolding(song, address);
	if (!holding.found()
	    || (holding.holder != Holder::MIDI_CLIP && holding.holder != Holder::SOUND
	        && holding.holder != Holder::NOTE_CLIP)) {
		return false;
	}
	const ParamCollectionSummary* const summary = holding.manager->getExpressionParamSetSummary();
	return summary == nullptr || summary->paramCollection == nullptr;
}

namespace {

/// The player of @p timeline, an instrument clip its instrument plays, bound to it again: the sets it plays then
/// include one the clip has just made.
void bind_clip_player(::TimelineCounter* timeline) {
	auto* const clip = static_cast<::Clip*>(timeline);
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
		return;
	}
	auto* const instrument_clip = static_cast<::InstrumentClip*>(clip);
	players::ActiveClipSets& player = static_cast<::Instrument*>(clip->output)->active_sets();
	if (player.clip() == instrument_clip) {
		player.bind(instrument_clip);
	}
}

} // namespace

namespace {

/// @p address's holding where it is an expression lane of an owner that keeps expression lanes; none elsewhere.
std::optional<Holding> expression_holding(::Song& song, const project::ParamAddress& address) {
	if (address.space != project::ParamSpace::EXPRESSION) {
		return std::nullopt;
	}
	const Holding holding = ownerOrBackedHolding(song, address);
	if (!holding.found()
	    || (holding.holder != Holder::MIDI_CLIP && holding.holder != Holder::SOUND
	        && holding.holder != Holder::NOTE_CLIP)) {
		return std::nullopt;
	}
	return holding;
}

/// The manager record @p address's owner's sets bind to, to read; null where the model holds none (a melodic row's,
/// which keeps its lanes in its own set).
const project::DocParamManager* tree_record_of(const project::Song& model, const project::ParamAddress& address) {
	switch (address.owner.kind) {
	case project::OwnerId::Kind::CLIP:
		return model.clip_params.find(address.owner.id);
	case project::OwnerId::Kind::INSTRUMENT:
	case project::OwnerId::Kind::DRUM:
		return model.backed_params.find(address.owner, address.clip_id);
	case project::OwnerId::Kind::SONG:
	case project::OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}

/// The key the store handle of @p address's owner names its manager record by.
ParamOwnerKey tree_key_of(const project::ParamAddress& address) {
	if (address.owner.kind == project::OwnerId::Kind::CLIP) {
		return project::ClipId{address.owner.id};
	}
	return project::BackedParamKey{.owner = address.owner, .clip_id = address.clip_id};
}

} // namespace

bool ensure_expression_set(::Song& song, const project::ParamAddress& address) {
	const std::optional<Holding> holding = expression_holding(song, address);
	if (!holding) {
		return false;
	}
	if (holding->manager->getExpressionParamSetSummary()->paramCollection != nullptr) {
		return true;
	}
	if (!holding->manager->ensureExpressionParamSetExists(address.owner.kind == project::OwnerId::Kind::DRUM)) {
		return false;
	}
	// The player of the clip takes the set now, before the edit's writes (a redo's included): it then plays them at
	// once, as `main`'s `AutoParam::setValueForRegion` sets the lane's value, where a bind left to the next block would
	// drop them and start the set at the clip's position.
	bind_clip_player(holding->timeline);
	return true;
}

bool holds_expression_part(const project::DocParamManager& set) {
	const std::optional<project::DocParamSet>* const part = storeFor(set, params::Kind::Expression);
	return part != nullptr && part->has_value();
}

void follow_expression_set(::Song& song, const project::OwnerKey& set) {
	const project::ParamAddress address =
	    project::ParamAddress::of(set.owner, {project::ParamSpace::EXPRESSION, plugin::ParamId{0}}, set.clip_id);
	const std::optional<Holding> holding = expression_holding(song, address);
	if (!holding) {
		return;
	}
	ParamCollectionSummary* const summary = holding->manager->getExpressionParamSetSummary();
	const project::DocParamManager* const record = tree_record_of(song.project, address);
	const bool recorded = record != nullptr && holds_expression_part(*record);
	if (recorded && summary->paramCollection == nullptr) {
		if (!ensure_expression_set(song, address)) {
			return;
		}
		// The set made again plays the record's lanes, offsets over its owner's baselines, as a load binds it
		auto* const made = static_cast<ParamSet*>(summary->paramCollection);
		const std::optional<project::OwnerId> owner =
		    project::baseline_owner_of(song.project, project::OwnerKey::of(address));
		made->setBaselineOwner(owner ? &song.project : nullptr, owner.value_or(project::OwnerId{}));
		made->bindTreeStore(ParamStoreHandle{.model = &song.project, .owner = tree_key_of(address)});
		made->projectFromStoreAfterRead(summary);
	}
	else if (!recorded && summary->paramCollection != nullptr && summary->paramCollection->domStoreIsExternal()) {
		// A set bound to a part its record no longer holds; one never bound (made by MPE input, binding on its first
		// touch) is no record's, and stays
		holding->manager->dropExpressionParamSet();
	}
}

project::DocAutoParam* doc_at(::Song& song, const project::ParamAddress& address) {
	const std::optional<LaneTarget> lane = lane_exact_found(song, address);
	return lane && lane->auto_param != nullptr ? doc_of(*lane) : nullptr;
}

bool automated_at(::Song& song, const project::ParamAddress& address) {
	// Its collection's own find, as a check reads: no lane marked changed, no owner relocated (doc_of does both). A
	// cable set has no find of its own, and reads through doc_of.
	const std::optional<LaneTarget> lane = lane_exact_found(song, address);
	if (!lane || lane->auto_param == nullptr) {
		return false;
	}
	const project::DocAutoParam* doc =
	    lane->kind == params::Kind::PatchCable ? doc_of(*lane) : lane->collection->readDocParamForKey(lane->param_id);
	return doc != nullptr && !doc->nodes().empty();
}

bool bend_automated_in(::Song& song, ::Clip& clip, LaneOwner owner, ::NoteRow* row) {
	const std::optional<project::ParamAddress> at = deluge::edits::ownerAddressAt(&song, &clip, owner, row);
	return at
	       && automated_at(song, project::ParamAddress::of(
	                                 at->owner, {project::ParamSpace::EXPRESSION, plugin::ParamId{0}}, at->clip_id));
}

std::optional<LaneTarget> lane_following_take(::Song& song, const project::ParamAddress& address) {
	const project::ParamAddress followed = followingTake(song, address);
	return paramInHolding(ownerOrBackedHolding(song, followed), followed, false, false);
}

std::optional<SoundCables> sound_cables_at(::Song& song, const project::ParamAddress& owner) {
	const Holding found = ownerOrBackedHolding(song, owner);
	if (!found.found() || found.holder != Holder::SOUND || found.manager == nullptr) {
		return std::nullopt;
	}
	Sound* const* sound = std::get_if<Sound*>(&found.owner);
	PatchCableSet* set = found.manager->getPatchCableSet();
	if (sound == nullptr || *sound == nullptr || set == nullptr) {
		return std::nullopt;
	}
	return SoundCables{*sound, found.manager, set};
}

std::optional<MidiCcs> midi_ccs_at(::Song& song, const project::ParamAddress& owner) {
	const Holding found = ownerOrBackedHolding(song, owner);
	if (!found.found() || found.holder != Holder::MIDI_CLIP) {
		return std::nullopt;
	}
	MIDIParamCollection* ccs = found.manager->getMIDIParamCollection();
	if (ccs == nullptr) {
		return std::nullopt;
	}
	// A track's own params are its active clip's (backed_holding_untyped): the clip is the one that holds them.
	::Clip* clip = found.timeline != nullptr && found.timeline != static_cast<::TimelineCounter*>(&song)
	                   ? static_cast<::Clip*>(found.timeline)
	                   : nullptr;
	if (clip == nullptr && owner.owner.kind == project::OwnerId::Kind::INSTRUMENT) {
		if (::Output* output = outputWithId(song, owner.owner.id)) {
			clip = output->getActiveClip();
		}
	}
	if (clip == nullptr || &clip->paramManager != found.manager) {
		return std::nullopt;
	}
	return MidiCcs{ccs, project::ParamAddress{.owner = project::OwnerId::clip(clip->id())}};
}

std::optional<LaneTarget> sound_lane_exact(::Song& song, const project::ParamAddress& owner) {
	const Holding found = ownerOrBackedHolding(song, owner);
	if (!found.found() || found.holder != Holder::SOUND) {
		return std::nullopt;
	}
	return found.lane(owner);
}

std::optional<uint32_t> takeFor(::Song& song, uint32_t output_id) {
	for (::Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->id() == output_id) {
			::Clip* active = output->getActiveClip();
			if (active == nullptr) {
				return std::nullopt;
			}
			return takeOf(song, *active, true)->id();
		}
	}
	return std::nullopt;
}

bool stutterAt(::Song& song, const project::ParamAddress& owner, bool begin) {
	const project::ParamAddress followed = followingTake(song, owner);
	const Holding found = ownerOrBackedHolding(song, followed);
	if (!found.found() || (found.holder != Holder::SOUND && found.holder != Holder::EFFECTABLE)) {
		return false;
	}
	const project::OwnerKey key = project::OwnerKey::of(followed);
	const model::EffectsOwner effects = *deluge::model::effects_owner_of(found.owner);
	auto* params = static_cast<ParamManagerForTimeline*>(found.manager);
	if (begin) {
		model::beginStutter(effects, *params, key);
	}
	else {
		model::endStutter(params, key);
	}
	if (found.holder == Holder::SOUND) {
		// A sound's flags are read from its stack
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		effects.sound->reassessRenderSkippingStatus(stack_of_holding(found, memory)->addSoundFlags());
	}
	return true;
}

bool grabRegionAt(::Song& song, const project::ParamAddress& owner, uint32_t pos, GrabFrom from) {
	// A held pad's region is a clip's (or the song's): an arranger row's backup has no position to grab from.
	const Holding found = holdingAt(song, followingTake(song, owner));
	if (!found.found()) {
		return false;
	}
	const bool holds = from == GrabFrom::MAIN_PARAMS ? found.manager->containsAnyMainParamCollections()
	                                                 : found.manager->containsAnyParamCollectionsIncludingExpression();
	if (!holds) {
		return false;
	}
	// The lanes' cursors are the render's: grabbed with the render held off; the collections' grab takes the stack
	deluge::playback::MoveSection section{"grabRegionAt"};
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	found.manager->toForTimeline()->grabValuesFromPos(pos, stack_of_holding(found, memory));
	return true;
}

std::optional<ParamLane> paramLaneFollowingTake(::Song& song, const project::ParamAddress& address) {
	const std::optional<LaneTarget> lane = lane_following_take(song, address);
	if (!lane || lane->collection == nullptr) {
		return std::nullopt;
	}
	return ParamLane{.kind = lane->collection->getParamKind(), .id = lane->param_id};
}

std::optional<int32_t> paramValueAt(::Song& song, const project::ParamAddress& address, uint32_t pos) {
	const std::optional<LaneTarget> lane = lane_following_take(song, address);
	if (!lane || lane->auto_param == nullptr) {
		return std::nullopt;
	}
	return players::valuePossiblyAtPos(*lane, static_cast<int32_t>(pos));
}

std::optional<LaneTarget> knobLaneAt(::Song& song, const ui::controls::KnobFocus& focus) {
	if (const auto* midi = std::get_if<ui::controls::MidiFocus>(&focus.owner); midi != nullptr && !midi->clip) {
		::Output* output = outputWithId(song, midi->track.output_id);
		if (output == nullptr || output->type != OutputType::MIDI_OUT) {
			return std::nullopt;
		}
		return LaneTarget{
		    .song = &song, .owner = deluge::model::owner_of(*output), .engine_manager = output->getParamManager(&song)};
	}
	const std::optional<project::ParamAddress> owner = ui::controls::knob_owner(focus);
	if (!owner) {
		return std::nullopt;
	}
	const project::ParamAddress followed = followingTake(song, *owner);
	const Holding found = ownerOrBackedHolding(song, followed);
	return found.found() ? std::optional{found.lane(followed)} : std::nullopt;
}

std::optional<LaneTarget> cable_lane_at(::Song& song, const project::ParamAddress& address, Polarity polarity) {
	if (address.space != project::ParamSpace::ENGINE || !instruments::classic::is_cable_depth(address.id)) {
		return std::nullopt;
	}
	const Holding owner = holdingAt(song, address);
	if (!owner.found() || owner.holder != Holder::SOUND) {
		return std::nullopt;
	}
	if (std::optional<LaneTarget> found = cableIn(owner, address.id, false, address)) {
		return adopt_derived(song, owner, address) ? cableIn(owner, address.id, false, address) : found;
	}
	const std::optional<LaneTarget> made = cableIn(owner, address.id, true, address);
	if (!made) {
		return std::nullopt;
	}
	// The new cable takes @p polarity in the model, recorded with its add; the compile waits for the publish
	const project::ParamAddress sound{address.owner, project::ParamSpace::ENGINE, {}, address.clip_id};
	if (const std::optional<size_t> index =
	        edits::cables::index_of_depth(edits::cables::list_at(song, sound), address.id)) {
		if (deluge::edits::cableEditInStep(song, sound, std::nullopt, [&] {
			    return edits::cables::set_polarity(
			        song, sound, *index, static_cast<deluge::instruments::classic::patch::CablePolarity>(polarity));
		    })) {
			// The lane is used at once: the set takes the polarity from the list now (decision 4)
			(void)owner.manager->getPatchCableSet()->rebuildFromList();
		}
	}
	return made;
}

} // namespace deluge::bridge
