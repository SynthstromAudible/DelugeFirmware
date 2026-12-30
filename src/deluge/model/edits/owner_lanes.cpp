#include "model/edits/owner_lanes.h"
#include "model/edits/write_recorder.h"

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/players/address_index.h"
#include "processing/players/playing_value.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::edits {

namespace {

using project::OwnerId;
using project::ParamSpace;

project::OwnerKey key_of(const bridge::ParamOwnerKey& key) {
	if (const auto* backed = std::get_if<project::BackedParamKey>(&key)) {
		return {.owner = backed->owner, .clip_id = backed->clip_id};
	}
	return {.owner = OwnerId::clip(std::to_underlying(std::get<project::ClipId>(key))), .clip_id = std::nullopt};
}

/// The model's sets of @p owner, or null where the model holds none (and for a NOTE_ROW owner, which it never does).
project::DocParamManager* model_sets(::Song& song, const project::OwnerKey& owner) {
	switch (owner.owner.kind) {
	case OwnerId::Kind::SONG:
		return &song.project.master_params;
	case OwnerId::Kind::CLIP:
		return song.project.clip_params.writable(owner.owner.id,
		                                         deluge::edits::sink<deluge::project::ClipParamRecords>(song.project));
	case OwnerId::Kind::INSTRUMENT:
	case OwnerId::Kind::DRUM:
		return song.project.backed_params.writable(
		    owner.owner, owner.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(song.project));
	case OwnerId::Kind::NOTE_ROW:
		break;
	}
	return nullptr;
}

/// The melodic row a NOTE_ROW owner names, or null.
::NoteRow* melodic_row(::Song& song, const OwnerId& owner) {
	::Clip* clip = song.clipForId(owner.id);
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT) {
		return nullptr;
	}
	return static_cast<::InstrumentClip*>(clip)->getNoteRowForYNote(owner.row);
}

void visit_set(project::DocParamSet& set, project::ParamAddress address, const LaneVisit& visit) {
	for (std::size_t i = 0; i < set.params.size(); i++) {
		address.id = plugin::ParamId{set.first.value + static_cast<uint32_t>(i)};
		visit(address, set.params[i]);
	}
}

void visit_model(project::DocParamManager& sets, const project::OwnerKey& owner, const LaneVisit& visit) {
	const project::ParamAddress base{.owner = owner.owner, .space = ParamSpace::ENGINE, .clip_id = owner.clip_id};
	for (std::optional<project::DocParamSet>& block : sets.engine_params) {
		if (block) {
			visit_set(*block, base, visit);
		}
	}
	if (sets.expression) {
		project::ParamAddress expression = base;
		expression.space = ParamSpace::EXPRESSION;
		visit_set(*sets.expression, expression, visit);
	}
	if (sets.arp) {
		project::ParamAddress arp = base;
		arp.space = ParamSpace::ARP;
		visit_set(*sets.arp, arp, visit);
	}
	for (project::DocCableDepth& depth : sets.cable_depths) {
		project::ParamAddress address = base;
		address.id = depth.depth;
		visit(address, depth.amount);
	}
	for (project::DocMidiParam& cc : sets.midi_params) {
		project::ParamAddress address = base;
		address.space = ParamSpace::MIDI_CC;
		address.id = plugin::ParamId{cc.cc};
		visit(address, cc.param);
	}
}

} // namespace

void for_each_lane(::Song& song, const project::OwnerKey& owner, const LaneVisit& visit) {
	if (owner.owner.kind != OwnerId::Kind::NOTE_ROW) {
		if (project::DocParamManager* sets = model_sets(song, owner)) {
			visit_model(*sets, owner, visit);
		}
		return;
	}
	::NoteRow* row = melodic_row(song, owner.owner);
	ExpressionParamSet* mpe = row != nullptr ? row->paramManager.getExpressionParamSet() : nullptr;
	if (mpe == nullptr) {
		return;
	}
	project::ParamAddress address{.owner = owner.owner, .space = ParamSpace::EXPRESSION};
	for (int32_t p = 0; p < mpe->getNumParams(); p++) {
		address.id = plugin::ParamId{static_cast<uint32_t>(p)};
		visit(address, *mpe->docForParam(p));
	}
}

std::optional<LaneOwnerSpan> row_owner(::Song& song, ::InstrumentClip& clip, ::NoteRow& row) {
	const int32_t length = row.loopLengthIfIndependent() != 0 ? row.loopLengthIfIndependent() : clip.loopLength();
	if (row.drum != nullptr) {
		const std::optional<bridge::ParamOwnerKey> key = bridge::tree_key_for(row.drum, &clip);
		if (!key || bridge::read_tree_slot(song.project, *key) == nullptr) {
			return std::nullopt;
		}
		return LaneOwnerSpan{.key = key_of(*key), .length = length};
	}
	if (row.paramManager.getExpressionParamSet() == nullptr) {
		return std::nullopt;
	}
	return LaneOwnerSpan{.key = {.owner = OwnerId::note_row(clip.id(), row.y()), .clip_id = std::nullopt},
	                     .length = length};
}

std::optional<LaneOwnerSpan> clip_owner(::Song& /*song*/, ::Clip& clip) {
	if (clip.output == nullptr) {
		return std::nullopt;
	}
	const std::optional<bridge::ParamOwnerKey> key = bridge::tree_key_for(clip.output, &clip);
	if (!key) {
		return std::nullopt;
	}
	return LaneOwnerSpan{.key = key_of(*key), .length = clip.loopLength()};
}

std::vector<LaneOwnerSpan> clip_wide_owners(::Song& song, ::Clip& clip) {
	std::vector<LaneOwnerSpan> owners;
	if (std::optional<LaneOwnerSpan> own = clip_owner(song, clip)) {
		owners.push_back(*own);
	}
	if (clip.type == ClipType::INSTRUMENT) {
		auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
		for (int32_t i = 0; i < std::ssize(instrument_clip.noteRows); i++) {
			if (std::optional<LaneOwnerSpan> row = row_owner(song, instrument_clip, instrument_clip.noteRows[i])) {
				owners.push_back(*row);
			}
		}
	}
	return owners;
}

project::DocAutoParam* lane_at(::Song& song, const project::ParamAddress& address) {
	if (address.owner.kind != OwnerId::Kind::NOTE_ROW) {
		return song.project.resolve_param(address, deluge::edits::recorder());
	}
	::NoteRow* row = melodic_row(song, address.owner);
	ExpressionParamSet* mpe = row != nullptr ? row->paramManager.getExpressionParamSet() : nullptr;
	if (mpe == nullptr || address.space != ParamSpace::EXPRESSION
	    || address.id.value >= static_cast<uint32_t>(mpe->getNumParams())) {
		return nullptr;
	}
	return mpe->docForParam(static_cast<int32_t>(address.id.value));
}

std::optional<bridge::LaneTarget> lane_target(::Song& song, const project::ParamAddress& address) {
	if (std::optional<bridge::LaneTarget> lane = players::AddressIndex::instance().lane(song, address)) {
		return lane;
	}
	return bridge::lane_exact_found(song, address);
}

LanePlay lane_play(::Song& song, const project::ParamAddress& address) {
	if (address.owner.kind == OwnerId::Kind::NOTE_ROW) {
		::NoteRow* row = melodic_row(song, address.owner);
		ExpressionParamSet* mpe = row != nullptr ? row->paramManager.getExpressionParamSet() : nullptr;
		if (mpe == nullptr) {
			return {};
		}
		const auto id = static_cast<int32_t>(address.id.value);
		return {.frame = mpe->frameOf(id), .playing = players::shownValue(*mpe, id)};
	}
	if (const std::optional<bridge::LaneTarget> lane = players::AddressIndex::instance().lane(song, address)) {
		return {.frame = bridge::frame_of(*lane), .playing = players::shownValue(*lane)};
	}
	return {.frame = {.baseline = project::baseline_for(song.project, address)}};
}

void end_takes(::Song& song, const project::OwnerKey& owner) {
	if (owner.owner.kind != OwnerId::Kind::NOTE_ROW) {
		modulation::endTakes(song, owner);
		return;
	}
	if (::NoteRow* row = melodic_row(song, owner.owner);
	    row != nullptr && row->paramManager.getExpressionParamSet() != nullptr) {
		modulation::endTake(*row->paramManager.getExpressionParamSet());
	}
}

void mark_lanes_changed(::Song& song, const project::OwnerKey& owner) {
	if (owner.owner.kind != OwnerId::Kind::NOTE_ROW) {
		modulation::markLanesChanged(song, owner);
		return;
	}
	if (::NoteRow* row = melodic_row(song, owner.owner);
	    row != nullptr && row->paramManager.getExpressionParamSet() != nullptr) {
		row->paramManager.getExpressionParamSet()->refreshAutomationFlags(
		    *row->paramManager.getExpressionParamSetSummary());
		modulation::markLanesChanged(*row->paramManager.getExpressionParamSet());
	}
}

} // namespace deluge::edits
