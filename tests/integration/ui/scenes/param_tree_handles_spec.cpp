// A param collection bound to its tree slot finds the slot by its key at each read: a slot erased and made again,
// at another address, is the one it reads.

#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/backed_params.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/param_automation.h"

#include "support/current_song.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

#include "cppspec.hpp"

using namespace deluge::ui::scenes;
namespace params = deluge::modulation::params;

namespace {

constexpr int64_t kMovedOffset = 123456789;

} // namespace

describe param_tree_handles(
    "param tree handles", $ {
	    it(
	        "a collection bound to a tree slot reads the slot made again after it was erased", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        deluge::test::make_current(f.song);
		        deluge::project::Song& project = f.song->project;
		        const std::optional<deluge::bridge::ParamOwnerKey> key =
		            deluge::bridge::tree_key_for(deluge::bridge::ParamOwner{f.instrument}, f.clip);
		        expect(key.has_value()).to_equal(true);
		        const auto* backed = std::get_if<deluge::project::BackedParamKey>(&*key);
		        expect(backed).not_().to_be_null();
		        if (backed == nullptr) {
			        return;
		        }
		        deluge::bridge::bind_clip_to_tree(project, *f.clip);
		        PatchedParamSet* const patchedSet = f.clip->paramManager.getPatchedParamSet();
		        PatchCableSet* const cableSet = f.clip->paramManager.getPatchCableSet();
		        expect(patchedSet).not_().to_be_null();
		        expect(cableSet).not_().to_be_null();
		        expect(deluge::bridge::bound_to_tree(f.clip->paramManager)).to_equal(true);
		        if (patchedSet == nullptr || cableSet == nullptr) {
			        return;
		        }
		        PatchedParamSet& patched = *patchedSet;
		        PatchCableSet& cables = *cableSet;

		        // The slot's lanes, one param and one depth moved
		        deluge::project::DocParamManager* const old = deluge::bridge::find_tree_slot(project, *key);
		        expect(old).not_().to_be_null();
		        if (old == nullptr) {
			        return;
		        }
		        deluge::project::DocParamManager moved = *old;
		        std::optional<deluge::project::DocParamSet>& movedSet =
		            *deluge::bridge::storeFor(moved, params::Kind::Patched);
		        expect(movedSet.has_value()).to_equal(true);
		        if (!movedSet.has_value()) {
			        return;
		        }
		        const auto lane = deluge::bridge::laneIndexOf(*movedSet, params::Kind::Patched, params::LOCAL_LPF_FREQ);
		        expect(lane.has_value()).to_equal(true);
		        if (!lane.has_value()) {
			        return;
		        }
		        movedSet->params[*lane].clip_offset = kMovedOffset;
		        expect(moved.cable_depths.empty()).to_equal(false);
		        if (moved.cable_depths.empty()) {
			        return;
		        }
		        moved.cable_depths.front().amount.clip_offset = kMovedOffset;

		        {
			        // Erased, then made again at another address: a spacer takes the freed node first
			        const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
			        project.backed_params.by_owner.erase(
			            *backed, deluge::edits::sink<deluge::project::BackedParamRecords>(project));
			        deluge::project::BackedParamKey spacer = *backed;
			        spacer.clip_id = 0xFFFF'FFFFu;
			        project.backed_params.put(spacer, deluge::project::DocParamManager{},
					                          deluge::edits::sink<deluge::project::BackedParamRecords>(project));
			        deluge::bridge::tree_slot(project, *key) = std::move(moved);
			        project.backed_params.by_owner.erase(
			            spacer, deluge::edits::sink<deluge::project::BackedParamRecords>(project));
		        }

		        deluge::project::DocAutoParam* read = patched.findDocParamForKey(params::LOCAL_LPF_FREQ);
		        expect(read).not_().to_be_null();
		        if (read != nullptr) {
			        expect(read->clip_offset).to_equal(kMovedOffset);
		        }
		        expect(cables.depthStore().empty()).to_equal(false);
		        if (!cables.depthStore().empty()) {
			        expect(cables.depthStore().front().amount.clip_offset).to_equal(kMovedOffset);
		        }
		        deluge::test::make_current(nullptr);
	        });
    });

CPPSPEC_SPEC(param_tree_handles)
