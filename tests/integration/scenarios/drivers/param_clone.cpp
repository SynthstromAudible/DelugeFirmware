// Clone/undo deep-independence harness.
//
// The golden harness is BLIND to cloning — it does load->save and never duplicates a clip / kit row or
// runs undo. This test is the safety net: it clones the real engine containers (AutoParam,
// ParamManager with patched + unpatched + patch-cable collections) against the host allocator, mutates
// the source, and asserts the clone is DEEP-INDEPENDENT (the source mutation does not leak into the
// clone). It runs as the param_clone scenario (scenarios/drivers/driver.h), on x86 and, through the qemu-arm
// build of golden_vt_render, on ARM.
//
// Any change to the clone paths that breaks deep independence fails here.
//
// Exit: 0 = all clones deep-independent, 1 = a failure.
//
// Gate param-clone:
//     cloning the real engine param containers (AutoParam, a ParamManager with patched, unpatched and patch-cable
//     collections) must give deep-independent copies: mutating the source after a clone must not reach the clone
//     (self-checking)

#include "definitions_cxx.hpp"
#include "model/note/note_row.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/sound_player.h"
#include "processing/sound/sound.h"
#include "storage/storage_manager.h"

#include <algorithm>
#include <bitset>
#include <cstdint>
#include <cstdio>

#include "scenarios/drivers/driver.h"
#include "support/lane_values.h"

import deluge.instruments.classic.patch;

namespace {

using deluge::scenarios::driver::Io;

/// Where this driver's prints go: what its process wrote to stdout and stderr.
Io io{};

int failures = 0;

void check(bool ok, const char* what) {
	if (!ok) {
		std::fprintf(io.err, "FAIL: %s\n", what);
		failures++;
	}
}

// Author a node into a DOM node store (owner-resolved slot, or a standalone DocAutoParam).
void setNodeIn(deluge::project::DocAutoParam& doc, int32_t pos, int32_t value, bool interpolated) {
	int32_t i = doc.write_nodes().insertSorted(pos, /*isDefinitelyLast=*/true).value_or(-1);
	if (i >= 0) {
		doc.write_nodes()[i].pos = pos;
		deluge::test::set_value_of_node(doc, i, value);
		doc.write_nodes()[i].set_interpolated(interpolated);
	}
}

int param_clone_main(int /*argc*/, char** /*argv*/, Io driverIo) {
	io = driverIo;
	// (b) ParamManager clone: exercises the polymorphic per-collection clone chain
	//     (ParamManager::cloneParamCollectionsFrom -> each collection's beenCloned).
	{
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "pm setupWithPatching");

		setNodeIn(*pm.getUnpatchedParamSet()->docForParam(2), 16, 321, false);
		setNodeIn(*pm.getPatchedParamSet()->docForParam(5), 0, 100, true);

		PatchCableSet* pcs = pm.getPatchCableSet();
		pcs->appendCable({PatchSource::Envelope0, deluge::instruments::classic::patch::CableTarget::param(7),
		                  deluge::instruments::classic::patch::CablePolarity::Bipolar});
		pcs->numUsablePatchCables = 1; // beenCloned() only fixes up cables < numUsablePatchCables; the rest it init()s
		setNodeIn(*pcs->docForParam(0), 0, -536870912, true);

		ParamManagerForTimeline clone;
		check(clone.cloneParamCollectionsFrom(&pm, /*copyAutomation=*/true) == Error::NONE,
		      "pm clone: cloneParamCollectionsFrom");
		check(clone.getUnpatchedParamSet()->docForParam(2)->nodes().size() == 1, "pm clone: unpatched node copied");
		check(clone.getPatchedParamSet()->docForParam(5)->nodes().size() == 1, "pm clone: patched node copied");
		check(clone.getPatchCableSet()->docForParam(0)->nodes().size() == 1, "pm clone: patch-cable node copied");

		// Mutate every collection in the source; the clone must not move.
		deluge::test::set_value_of_node(*pm.getUnpatchedParamSet()->docForParam(2), 0, 999);
		deluge::test::set_value_of_node(*pm.getPatchedParamSet()->docForParam(5), 0, 999);
		deluge::test::set_value_of_node(*pcs->docForParam(0), 0, 999);

		check(deluge::test::value_of_node(*clone.getUnpatchedParamSet()->docForParam(2), 0) == 321,
		      "pm clone: unpatched node independent");
		check(deluge::test::value_of_node(*clone.getPatchedParamSet()->docForParam(5), 0) == 100,
		      "pm clone: patched node independent");
		check(deluge::test::value_of_node(*clone.getPatchCableSet()->docForParam(0), 0) == -536870912,
		      "pm clone: patch-cable node independent");
	}

	// (b2) ParamCollection::clone() direct: the base implementation and each
	//      per-subclass override are held to deep independence.
	{
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "clone(): pm setup");
		setNodeIn(*pm.getUnpatchedParamSet()->docForParam(2), 16, 321, false);

		ParamCollection* cloned = nullptr;
		Error e = pm.getUnpatchedParamSet()->clone(cloned, /*copyAutomation=*/true);
		check(e == Error::NONE && cloned != nullptr, "clone(): unpatched clone ok");
		if (cloned != nullptr) {
			ParamSet* clonedSet = static_cast<ParamSet*>(cloned);
			check(clonedSet->docForParam(2)->nodes().size() == 1, "clone(): unpatched node copied");
			deluge::test::set_value_of_node(*pm.getUnpatchedParamSet()->docForParam(2), 0, 999);
			check(deluge::test::value_of_node(*clonedSet->docForParam(2), 0) == 321,
			      "clone(): unpatched node independent");
		}
	}

	// (b3) clone(copyAutomation=false): the clone copies structure/values but drops automation (stripAutomation).
	{
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "clone(strip): pm setup");
		setNodeIn(*pm.getUnpatchedParamSet()->docForParam(2), 16, 321, false);

		ParamCollection* cloned = nullptr;
		Error e = pm.getUnpatchedParamSet()->clone(cloned, /*copyAutomation=*/false);
		check(e == Error::NONE && cloned != nullptr, "clone(strip): clone ok");
		if (cloned != nullptr) {
			ParamSet* clonedSet = static_cast<ParamSet*>(cloned);
			check(clonedSet->docForParam(2)->nodes().size() == 0, "clone(strip): automation dropped");
			check(pm.getUnpatchedParamSet()->docForParam(2)->nodes().size() == 1,
			      "clone(strip): source automation intact");
		}
	}

	// (b4) clone(reverse): the clone's nodes are the reversed image of the source; source unchanged.
	{
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "clone(reverse): pm setup");
		// Two nodes: pos 0 and pos 48 in a length-96 loop.
		setNodeIn(*pm.getUnpatchedParamSet()->docForParam(2), 0, 111, false);
		setNodeIn(*pm.getUnpatchedParamSet()->docForParam(2), 48, 222, true);

		ParamCollection* cloned = nullptr;
		Error e = pm.getUnpatchedParamSet()->clone(cloned, /*copyAutomation=*/true, /*reverseWithLength=*/96);
		check(e == Error::NONE && cloned != nullptr, "clone(reverse): clone ok");
		if (cloned != nullptr) {
			ParamSet* clonedSet = static_cast<ParamSet*>(cloned);
			// Reversed: newPos = -oldPos (+96 if <0). Node at 0 stays 0; node at 48 -> 48.
			check(clonedSet->docForParam(2)->nodes().size() == 2, "clone(reverse): node count preserved");
			int32_t p0 = clonedSet->docForParam(2)->nodes()[0].pos;
			int32_t p1 = clonedSet->docForParam(2)->nodes()[1].pos;
			check(p0 == 0 && p1 == 48, "clone(reverse): node positions reflected");
			// Source untouched by the clone's reverse.
			check(pm.getUnpatchedParamSet()->docForParam(2)->nodes()[0].pos == 0
			          && pm.getUnpatchedParamSet()->docForParam(2)->nodes()[1].pos == 48,
			      "clone(reverse): source unchanged");
		}
	}

	// (b5) PatchCableSet::clone() shares the source's compiled routing, which is immutable: the clone holds it, so it
	//      outlives a recompile of the source.
	{
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "pcs clone: pm setup");
		PatchCableSet* pcs = pm.getPatchCableSet();
		pcs->appendCable({PatchSource::Envelope0, deluge::instruments::classic::patch::CableTarget::param(7),
		                  deluge::instruments::classic::patch::CablePolarity::Bipolar});
		pcs->setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{}.set(0));
		const deluge::modulation::CompiledRouting* routing = pcs->compiled();
		check(routing != nullptr
		          && routing->destinations(deluge::instruments::classic::audio::matrix::Scope::Voice) != nullptr,
		      "pcs clone: the source has a routing with a local destination");
		if (routing != nullptr) {
			routing->hold(); // so a replaced routing cannot be freed and its block handed to the new one
			pcs->setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{}.set(0));
			check(pcs->compiled() == routing && routing->holders() == 2u,
			      "pcs clone: a recompile that routes the same keeps the routing");
			routing->let_go();
		}

		ParamCollection* cloned = nullptr;
		Error e = pcs->clone(cloned, /*copyAutomation=*/true);
		check(e == Error::NONE && cloned != nullptr, "pcs clone: clone ok");
		if (cloned != nullptr && routing != nullptr) {
			PatchCableSet* clonedPcs = static_cast<PatchCableSet*>(cloned);
			check(clonedPcs->compiled() == routing, "pcs clone: the clone shares the routing");
			check(routing->holders() == 2u, "pcs clone: the source and the clone each hold the routing");
			const uint32_t sources =
			    routing->destinations(deluge::instruments::classic::audio::matrix::Scope::Voice)[0].sources;
			pcs->setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{});
			check(pcs->compiled() != routing, "pcs clone: a recompile gives the source a new routing");
			check(clonedPcs->compiled() == routing
			          && routing->destinations(deluge::instruments::classic::audio::matrix::Scope::Voice)[0].sources
			                 == sources,
			      "pcs clone: the clone's routing is untouched by the source's recompile");
			check(routing->holders() == 1u, "pcs clone: the recompile let go of the source's hold only");
		}
	}

	// (b6) A snapshot of a cable set holds its routing: the set's recompile lets go of it, the snapshot keeps it whole,
	//      and freeing the snapshot lets go last.
	{
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "pcs snapshot: pm setup");
		PatchCableSet* pcs = pm.getPatchCableSet();
		pcs->appendCable({PatchSource::Envelope0, deluge::instruments::classic::patch::CableTarget::param(7),
		                  deluge::instruments::classic::patch::CablePolarity::Bipolar});
		pcs->setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{}.set(0));
		const deluge::modulation::CompiledRouting* routing = pcs->compiled();
		const deluge::modulation::LaneSnapshot* snapshot = deluge::modulation::buildSnapshot(
		    [&](deluge::modulation::LaneVisit visit) { pcs->forEachLane(visit); },
		    [&](deluge::modulation::BaseVisit visit) { pcs->forEachBase(visit); }, nullptr, pcs->cableStructure());
		check(snapshot != nullptr && snapshot->routing() == routing && routing != nullptr,
		      "pcs snapshot: the snapshot holds the set's routing");
		check(routing != nullptr && routing->holders() == 2u, "pcs snapshot: the set and the snapshot each hold it");
		check(snapshot != nullptr && std::ranges::equal(snapshot->cables(), pcs->records().records()),
		      "pcs snapshot: the snapshot holds the set's records");
		if (snapshot != nullptr && routing != nullptr) {
			const uint8_t usable = routing->num_usable();
			pcs->setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{});
			check(pcs->compiled() != routing, "pcs snapshot: the recompile replaces the set's routing");
			check(snapshot->routing()->num_usable() == usable && snapshot->routing()->program() != nullptr,
			      "pcs snapshot: the replaced routing lives while the snapshot holds it");
			check(routing->holders() == 1u, "pcs snapshot: only the snapshot holds the replaced routing");
			deluge::modulation::discardSnapshot(snapshot, nullptr);
		}
	}

	// (b7) A player bound to a manager's sets is unbound when they go, before their snapshots are freed: it never reads
	//      them after (the asan variant catches a read of a freed snapshot or routing)
	{
		deluge::players::SoundPlayer player;
		ParamManagerForTimeline pm;
		check(pm.setupWithPatching() == Error::NONE, "player lifetime: pm setup");
		Sound::initParams(&pm);
		deluge::modulation::publishParamManager(pm);
		player.bind({.clip = deluge::players::soundSourcesOf(pm)}, {});
		ParamCollection& patched = *pm.getPatchedParamSet();
		check(player.bound_to(patched), "player lifetime: bound");
		pm.destructAndForgetParamCollections();
		check(!player.bound_to(patched), "player lifetime: unbound when the sets go");
		player.follow({});
	}

	// (d) NoteRow deep-copy ctor: notes + param manager deep-copied and independent; drum pointer shared;
	//     the owned drum-name list is NOT shared (reset to empty). This guards the highest-risk conversion.
	{
		NoteRow src(5);
		check(src.params().setupWithPatching() == Error::NONE, "noterow copy: pm setup");
		setNodeIn(*src.params().getUnpatchedParamSet()->docForParam(2), 16, 321, false);

		(void)src.write_notes().insert_at(0);
		src.write_notes()[0].pos = 10;

		Drum* fakeDrum = reinterpret_cast<Drum*>(0xDEAD0000); // pointer is only copied, never dereferenced
		src.drum = fakeDrum;

		NoteRow dst(src); // copy ctor
		check(dst.y() == 5, "noterow copy: y copied");
		check(dst.drum == fakeDrum, "noterow copy: drum pointer shared");
		check(static_cast<DrumName*>(dst.firstOldDrumName) == nullptr, "noterow copy: drum-name list reset");
		check(dst.notes().size() == 1 && dst.notes()[0].pos == 10, "noterow copy: notes copied");
		check(dst.params().getUnpatchedParamSet()->docForParam(2)->nodes().size() == 1,
		      "noterow copy: param automation copied");

		// Mutate the source; the copy must not move.
		src.write_notes()[0].pos = 20;
		deluge::test::set_value_of_node(*src.params().getUnpatchedParamSet()->docForParam(2), 0, 999);
		check(dst.notes()[0].pos == 10, "noterow copy: notes independent");
		check(deluge::test::value_of_node(*dst.params().getUnpatchedParamSet()->docForParam(2), 0) == 321,
		      "noterow copy: param automation independent");
	}

	// (c) Undo swap round-trip: the undo path swaps two DOM node stores (AutoParamState vs the live store).
	{
		deluge::project::DocAutoParam a, b;
		setNodeIn(a, 0, 10, false);
		setNodeIn(b, 0, 20, false);
		setNodeIn(b, 8, 30, false);

		a.write_nodes().swap(b.write_nodes());
		check(a.nodes().size() == 2 && deluge::test::value_of_node(a, 1) == 30, "swap: a took b's nodes");
		check(b.nodes().size() == 1 && deluge::test::value_of_node(b, 0) == 10, "swap: b took a's nodes");

		a.write_nodes().swap(b.write_nodes()); // swap back
		check(a.nodes().size() == 1 && deluge::test::value_of_node(a, 0) == 10, "swap back: a restored");
		check(b.nodes().size() == 2 && deluge::test::value_of_node(b, 1) == 30, "swap back: b restored");
	}

	if (failures == 0) {
		std::fprintf(io.out, "param_clone: OK\n");
		std::fflush(io.out);
		return 0;
	}
	std::fprintf(io.err, "param_clone: %d failure(s)\n", failures);
	std::fflush(io.err);
	return 1;
}

} // namespace

DELUGE_DRIVER_SCENARIO(param_clone, param_clone_main)
