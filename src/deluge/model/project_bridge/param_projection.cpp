/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "model/project_bridge/param_projection.h"
#include "definitions_cxx.hpp"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/playing_value.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <vector>

namespace deluge::bridge {

using namespace deluge::project;

// Projection operates on the owner-resolved DOM store. There is no bare-AutoParam form: an AutoParam holds no node
// storage.
namespace {
/// @brief The baseline a copy of a lane over @p baseline is over: 0, or with KEPT its own.
int32_t copyBaseline(CopyFrame frame, int32_t baseline) {
	return frame == CopyFrame::KEPT ? baseline : kUnownedBaseline;
}

/// @brief @p cables' depth lanes, copied over baseline 0 (every copy is in no owner's store), or with KEPT as stored.
std::vector<DocCableDepth> copiedDepths(PatchCableSet& cables, CopyFrame frame) {
	std::vector<DocCableDepth> depths = cables.depthStore();
	if (frame == CopyFrame::KEPT) {
		return depths;
	}
	for (DocCableDepth& depth : depths) {
		const int32_t baseline = cables.baselineOf(static_cast<int32_t>(cableWordOf(depth.depth)));
		depth.amount.clip_offset = add_saturating(depth.amount.clip_offset, int64_t{baseline});
	}
	return depths;
}
} // namespace

DocParamSet toDocParamSet(ParamSet& paramSet) {
	const deluge::project::LaneWriteScope lane_scope{
	    deluge::project::LaneWrite::Fresh}; // the lanes of a copy being built
	// Owner-resolve each param's node store (docForParam) so a bound set serialises the DOM store's nodes. The
	// scalar is what plays here; the save path uses toDocParamSetFromStore (below) to read the
	// store's authoritative scalar instead.
	DocParamSet doc;
	doc.first = firstParamId(paramSet.getParamKind());
	int32_t numParams = paramSet.getNumParams();
	doc.params.resize(numParams);
	// The doc holds its lanes in id order; p is the runtime's index
	for (int32_t p = 0; p < numParams; p++) {
		DocAutoParam& lane = doc.params[*laneIndexOf(doc, paramSet.getParamKind(), p)];
		lane.absolute_nodes = paramSet.docForParam(p)->absolute_nodes;
		// A copy holds its values over baseline 0: it is in no owner's store
		assign_values(lane, kUnownedBaseline, *paramSet.docForParam(p), paramSet.baselineOf(p));
		set_base(lane, kUnownedBaseline, deluge::players::shownValue(paramSet, p));
	}
	return doc;
}

DocParamSet toDocParamSetFromStore(ParamSet& paramSet, CopyFrame frame) {
	const deluge::project::LaneWriteScope lane_scope{
	    deluge::project::LaneWrite::Fresh}; // the lanes of a copy being built
	// Serialise both value and nodes from the owner-resolved DOM store, the authoritative record. Every persistent
	// value-setter (initParams, the DOM-first reads, edits, the setupAs*/initAmount preset builders) writes
	// docForParam's base, so the store holds the value to persist with no engine read.
	DocParamSet doc;
	doc.first = firstParamId(paramSet.getParamKind());
	int32_t numParams = paramSet.getNumParams();
	doc.params.resize(numParams);
	for (int32_t p = 0; p < numParams; p++) {
		deluge::project::DocAutoParam* slot = paramSet.docForParam(p);
		DocAutoParam& lane = doc.params[*laneIndexOf(doc, paramSet.getParamKind(), p)];
		lane.absolute_nodes = slot->absolute_nodes;
		const int32_t baseline = paramSet.baselineOf(p);
		assign_values(lane, copyBaseline(frame, baseline), *slot, baseline);
	}
	return doc;
}

void fromDocParamSet(const DocParamSet& doc, ParamSet& paramSet) {
	// Owner-resolve each param's node store (docForParam), so the projection lands in the set's DOM store
	// (where the engine reads it) rather than the AutoParam's inline storage.
	for (int32_t p = 0; p < paramSet.getNumParams(); p++) {
		const std::optional<size_t> lane = laneIndexOf(doc, paramSet.getParamKind(), p);
		if (!lane) {
			continue;
		}
		assign_values(*paramSet.docForParam(p), paramSet.baselineOf(p), doc.params[*lane], kUnownedBaseline);
	}
}

namespace params = deluge::modulation::params;

namespace {
using deluge::modulation::params::Kind;
// Slot 0 holds the unpatched ParamSet, a MIDI-CC collection or (on a MIDI or gate kit row) the arp's set; only the
// first is projected here. The unpatched set's own `kind` is often still NONE (the owner sets UNPATCHED_SOUND/GLOBAL
// later), so identify it positionally: present and neither of the others.
bool isUnpatchedSetSlot(ParamCollection* c) {
	return c != nullptr && c->getParamKind() != Kind::Midi && c->getParamKind() != Kind::Arp;
}

// Recompute a collection summary's automation flags from the live params after projection. The flags are
// only ever set incrementally during normal reads/edits (there is no post-load rebuild), so a projection
// that drives the live manager must set them or automation won't play back.
void refreshAutomationFlags(ParamSet& set, ParamCollectionSummary& summary) {
	for (int32_t i = 0; i < kMaxNumUnsignedIntegerstoRepAllParams; i++) {
		summary.whichParamsAreAutomated[i] = 0;
	}
	int32_t numParams = set.getNumParams();
	for (int32_t p = 0; p < numParams; p++) {
		if (set.params[p].isAutomated(*set.docForParam(p))) {
			set.paramHasAutomationNow(&summary, p);
		}
	}
}
} // namespace

DocParamManager toDocParamManager(ParamManager& paramManager) {
	DocParamManager doc;
	// Fixed slot layout: [0] unpatched (or MIDI, not projected here), [1] patched, [2] patch cables; the arp's set
	// and the expression set at their offsets.
	if (ParamCollection* c = paramManager.summaries[0].paramCollection; isUnpatchedSetSlot(c)) {
		*storeFor(doc, c->getParamKind()) = toDocParamSet(*static_cast<ParamSet*>(c));
	}
	if (ParamCollection* c = paramManager.summaries[1].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::Patched) {
		*storeFor(doc, Kind::Patched) = toDocParamSet(*static_cast<ParamSet*>(c));
	}
	if (paramManager.getExpressionParamSetOffset() != 0) {
		if (ExpressionParamSet* e = paramManager.getExpressionParamSet(); e != nullptr) {
			doc.expression = toDocParamSet(*e);
		}
	}
	if (ArpParamSet* arp = paramManager.getArpParamSet(); arp != nullptr) {
		doc.arp = toDocParamSet(*arp);
	}
	// Slot [2]: patch cables.
	if (ParamCollection* c = paramManager.summaries[2].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::PatchCable) {
		doc.cable_depths = copiedDepths(*static_cast<PatchCableSet*>(c), CopyFrame::UNOWNED);
	}
	return doc;
}

DocParamManager toDocParamManagerFromStore(ParamManager& paramManager, CopyFrame frame) {
	const deluge::project::LaneWriteScope lane_scope{
	    deluge::project::LaneWrite::Fresh}; // the lanes of a copy being built
	// Patched/unpatched/expression scalars from the DOM store (toDocParamSetFromStore); the cable depths are the
	// set's lanes either way. Used by the Sound save path so the persisted values come from the authoritative store,
	// never what plays.
	DocParamManager doc;
	if (ParamCollection* c = paramManager.summaries[0].paramCollection; isUnpatchedSetSlot(c)) {
		*storeFor(doc, c->getParamKind()) = toDocParamSetFromStore(*static_cast<ParamSet*>(c), frame);
	}
	if (ParamCollection* c = paramManager.summaries[1].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::Patched) {
		*storeFor(doc, Kind::Patched) = toDocParamSetFromStore(*static_cast<ParamSet*>(c), frame);
	}
	if (paramManager.getExpressionParamSetOffset() != 0) {
		if (ExpressionParamSet* e = paramManager.getExpressionParamSet(); e != nullptr) {
			doc.expression = toDocParamSetFromStore(*e, frame);
		}
	}
	if (ArpParamSet* arp = paramManager.getArpParamSet(); arp != nullptr) {
		doc.arp = toDocParamSetFromStore(*arp, frame);
	}
	if (ParamCollection* c = paramManager.summaries[2].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::PatchCable) {
		doc.cable_depths = copiedDepths(*static_cast<PatchCableSet*>(c), frame);
	}
	return doc;
}

std::vector<DocMidiParam> toDocMidiParams(MIDIParamCollection& midi, CopyFrame frame) {
	const deluge::project::LaneWriteScope lane_scope{
	    deluge::project::LaneWrite::Fresh}; // the lanes of a copy being built
	// Copy each CC param's identity (cc) + value/nodes. Nodes come from the CC's CURRENT store via docForParam —
	// the bound tree entry when bound (where runtime edits land), the inline nodes_ otherwise — NOT the inline
	// store directly (which goes stale once bound, so reading it would drop edits on save).
	std::vector<DocMidiParam> out;
	out.reserve(midi.params.size());
	for (int32_t i = 0; i < std::ssize(midi.params); i++) {
		// Value and nodes both come from the CC's current store via docForParam (the bound tree entry when bound,
		// where the read seeds the base and runtime edits land, else the inline nodes_). Reading
		// what plays would make the players the source of the scalar.
		deluge::project::DocAutoParam* d = midi.docForParam(i);
		DocMidiParam& entry = out.emplace_back(DocMidiParam{.cc = midi.params[i].cc});
		const int32_t baseline = midi.baselineOf(midi.params[i].cc);
		assign_values(entry.param, copyBaseline(frame, baseline), *d, baseline);
	}
	return out;
}

void fromDocParamManager(const DocParamManager& doc, ParamManager& paramManager) {
	if (ParamCollection* c = paramManager.summaries[0].paramCollection; isUnpatchedSetSlot(c)) {
		if (const std::optional<DocParamSet>& unpatched = *storeFor(doc, c->getParamKind())) {
			ParamSet& set = *static_cast<ParamSet*>(c);
			fromDocParamSet(*unpatched, set);
			refreshAutomationFlags(set, paramManager.summaries[0]);
		}
	}
	if (const std::optional<DocParamSet>& patched = *storeFor(doc, Kind::Patched)) {
		if (ParamCollection* c = paramManager.summaries[1].paramCollection;
		    c != nullptr && c->getParamKind() == Kind::Patched) {
			ParamSet& set = *static_cast<ParamSet*>(c);
			fromDocParamSet(*patched, set);
			refreshAutomationFlags(set, paramManager.summaries[1]);
		}
	}
	if (doc.expression) {
		if (ExpressionParamSet* e = paramManager.getExpressionParamSet(); e != nullptr) {
			fromDocParamSet(*doc.expression, *e);
			if (ParamCollectionSummary* s = paramManager.getExpressionParamSetSummary(); s != nullptr) {
				refreshAutomationFlags(*e, *s);
			}
		}
	}
	if (doc.arp) {
		if (ArpParamSet* arp = paramManager.getArpParamSet(); arp != nullptr) {
			fromDocParamSet(*doc.arp, *arp);
			refreshAutomationFlags(*arp, *paramManager.getArpParamSetSummary());
		}
	}
	// Cable depths: the topology is the instrument's records; the projection carries the depth lanes.
	if (ParamCollection* c = paramManager.summaries[2].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::PatchCable) {
		PatchCableSet* pcs = static_cast<PatchCableSet*>(c);
		for (int32_t i = 0; i < pcs->numPatchCables; i++) {
			const deluge::plugin::ParamId id = cable_depth(pcs->patchCables[i].from, pcs->patchCables[i].destination);
			for (const DocCableDepth& lane : doc.cable_depths) {
				if (lane.depth == id) {
					assign_values(*pcs->docForParam(i), pcs->baselineOfCable(i), lane.amount, kUnownedBaseline);
				}
			}
		}
	}
}

bool setUnpatchedValueDomFirst(DocParamManager& store, int32_t p, int32_t value) {
	std::optional<DocParamSet>& unpatched = *storeFor(store, Kind::UnpatchedGlobal);
	if (!unpatched || p < 0 || p >= static_cast<int32_t>(unpatched->params.size())) {
		return false;
	}
	// The base (params[p] is the runtime's index p: a global effectable's store keeps its lanes in runtime order). Only
	// the value changed, not the nodes.
	// A global effectable's store with no owner baselines: the song's, or one being built
	deluge::project::set_base(unpatched->params[p], deluge::project::kUnownedBaseline, value);
	return true;
}

} // namespace deluge::bridge
