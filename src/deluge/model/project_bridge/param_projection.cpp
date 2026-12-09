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
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/playing_value.h"
#include <algorithm>
#include <cstdint>

namespace deluge::bridge {

using namespace deluge::project;

// Projection operates on the owner-resolved DOM store. There is no bare-AutoParam form: an AutoParam holds no node
// storage.
DocParamSet toDocParamSet(ParamSet& paramSet) {
	// Owner-resolve each param's node store (docForParam) so a bound set serialises the DOM store's nodes. The
	// scalar comes from the engine cursor here; the save path uses toDocParamSetFromStore (below) to read the
	// store's authoritative scalar instead.
	DocParamSet doc;
	doc.first = firstParamId(paramSet.getParamKind());
	int32_t numParams = paramSet.getNumParams();
	doc.params.resize(numParams);
	// The doc holds its lanes in id order; p is the runtime's index
	for (int32_t p = 0; p < numParams; p++) {
		doc.params[*laneIndexOf(doc, paramSet.getParamKind(), p)] =
		    toDocAutoParam(deluge::players::shownValue(paramSet, p), paramSet.docForParam(p)->nodes);
	}
	return doc;
}

DocParamSet toDocParamSetFromStore(ParamSet& paramSet) {
	// Serialise both value and nodes from the owner-resolved DOM store, the authoritative record. Every persistent
	// value-setter (initParams, the DOM-first reads, edits, the setupAs*/initAmount preset builders) writes
	// docForParam->current_value, so the store holds the value to persist with no engine read.
	DocParamSet doc;
	doc.first = firstParamId(paramSet.getParamKind());
	int32_t numParams = paramSet.getNumParams();
	doc.params.resize(numParams);
	for (int32_t p = 0; p < numParams; p++) {
		deluge::project::DocAutoParam* slot = paramSet.docForParam(p);
		doc.params[*laneIndexOf(doc, paramSet.getParamKind(), p)] = toDocAutoParam(slot->current_value, slot->nodes);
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
		int32_t value = 0;
		fromDocAutoParam(doc.params[*lane], value, paramSet.docForParam(p)->nodes);
		paramSet.params[p].setBase(*paramSet.docForParam(p), value); // the base, which readers take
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
		doc.cable_depths = static_cast<PatchCableSet*>(c)->depthStore();
	}
	return doc;
}

DocParamManager toDocParamManagerFromStore(ParamManager& paramManager) {
	// Patched/unpatched/expression scalars from the DOM store (toDocParamSetFromStore); the cable depths are the
	// set's lanes either way. Used by the Sound save path so the persisted values come from the authoritative store,
	// never the engine cursor.
	DocParamManager doc;
	if (ParamCollection* c = paramManager.summaries[0].paramCollection; isUnpatchedSetSlot(c)) {
		*storeFor(doc, c->getParamKind()) = toDocParamSetFromStore(*static_cast<ParamSet*>(c));
	}
	if (ParamCollection* c = paramManager.summaries[1].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::Patched) {
		*storeFor(doc, Kind::Patched) = toDocParamSetFromStore(*static_cast<ParamSet*>(c));
	}
	if (paramManager.getExpressionParamSetOffset() != 0) {
		if (ExpressionParamSet* e = paramManager.getExpressionParamSet(); e != nullptr) {
			doc.expression = toDocParamSetFromStore(*e);
		}
	}
	if (ArpParamSet* arp = paramManager.getArpParamSet(); arp != nullptr) {
		doc.arp = toDocParamSetFromStore(*arp);
	}
	if (ParamCollection* c = paramManager.summaries[2].paramCollection;
	    c != nullptr && c->getParamKind() == Kind::PatchCable) {
		doc.cable_depths = static_cast<PatchCableSet*>(c)->depthStore();
	}
	return doc;
}

std::vector<DocMidiParam> toDocMidiParams(MIDIParamCollection& midi) {
	// Copy each CC param's identity (cc) + value/nodes. Nodes come from the CC's CURRENT store via docForParam —
	// the bound tree entry when bound (where runtime edits land), the inline nodes_ otherwise — NOT the inline
	// store directly (which goes stale once bound, so reading it would drop edits on save).
	std::vector<DocMidiParam> out;
	out.reserve(midi.params.size());
	for (int32_t i = 0; i < std::ssize(midi.params); i++) {
		// Value and nodes both come from the CC's current store via docForParam (the bound tree entry when bound,
		// where the read seeds current_value and runtime edits land, else the inline nodes_). Reading
		// param.currentValue (the engine cursor) would make the engine the source of the scalar.
		deluge::project::DocAutoParam* d = midi.docForParam(i);
		out.push_back(DocMidiParam{
		    .cc = midi.params[i].cc,
		    .param = toDocAutoParam(d->current_value, d->nodes),
		});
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
					int32_t value = 0;
					fromDocAutoParam(lane.amount, value, pcs->docForParam(i)->nodes);
					pcs->patchCables[i].param.setBase(*pcs->docForParam(i), value); // the base, which readers take
				}
			}
		}
	}
}

bool setUnpatchedValueDomFirst(DocParamManager& store, int32_t p, int32_t value, AutoParam& engineParam) {
	std::optional<DocParamSet>& unpatched = *storeFor(store, Kind::UnpatchedGlobal);
	if (!unpatched || p < 0 || p >= static_cast<int32_t>(unpatched->params.size())) {
		return false;
	}
	// The base (params[p] is the runtime's index p: a global effectable's store keeps its lanes in runtime order) and
	// what plays. Only the value changed, not the nodes, which the engine owner-resolves from this same store.
	engineParam.setBase(unpatched->params[p], value);
	return true;
}

} // namespace deluge::bridge
